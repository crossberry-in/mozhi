/* mz_zip.cpp — minimal, dependency-free ZIP reader for package installs.
 *
 * Implements just enough of PKWARE's APPNOTE to unpack the packages the
 * Mozhi toolchain distributes (<name>.mz.pkg.zip):
 *
 *   - central-directory driven (like the npm launcher's zip.js reader),
 *     so local-header data-descriptor variants are handled correctly;
 *   - compression methods 0 (store) and 8 (deflate, RFC 1951); deflate
 *     decoding is a self-contained canonical-Huffman inflate modeled on
 *     the classic puff algorithm — no external zlib dependency, so the
 *     same code ships in glibc, musl (Alpine) and macOS builds;
 *   - ZIP64 is rejected explicitly (budgets keep packages far below it);
 *   - every file is CRC-32 verified; budgets and entry-name safety rules
 *     match npm/lib/zip.js (4096 entries, 64 MiB/file, 128 MiB total,
 *     no absolute paths / drive letters / ".." / NUL).
 */
#include "mz_zip.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace {

const unsigned long long MAX_ENTRIES = 4096ull;
const unsigned long long MAX_FILE_BYTES = 64ull * 1024 * 1024;
const unsigned long long MAX_TOTAL_BYTES = 128ull * 1024 * 1024;

bool fail(std::string* err, const std::string& msg) {
    if (err && err->empty()) *err = msg;
    return false;
}

/* ---------------- little-endian readers ---------------- */

unsigned int rd_u16(const unsigned char* p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

unsigned int rd_u32(const unsigned char* p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

/* ---------------- filesystem helpers ---------------- */

bool is_dir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool mkdirs(const std::string& path) {
    if (path.empty()) return false;
    std::string cur;
    size_t i = 0;
    if (path[0] == '/') { cur = "/"; i = 1; }
    while (i <= path.size()) {
        size_t next = path.find('/', i);
        if (next == std::string::npos) next = path.size();
        if (next > i) {
            cur += path.substr(i, next - i);
            if (!is_dir(cur) && mkdir(cur.c_str(), 0755) != 0) return false;
            cur += "/";
        }
        i = next + 1;
    }
    return is_dir(path);
}

/* ---------------- CRC-32 (IEEE, zlib polynomial) ---------------- */

unsigned int crc32_update(unsigned int crc, const unsigned char* buf, size_t n) {
    static unsigned int table[256];
    static bool table_ready = false;
    if (!table_ready) {
        for (unsigned int k = 0; k < 256; k++) {
            unsigned int c = k;
            for (int j = 0; j < 8; j++) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[k] = c;
        }
        table_ready = true;
    }
    unsigned int c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c = table[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

/* ---------------- inflate (RFC 1951, puff-style) ---------------- */

const unsigned short LEN_BASE[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const unsigned char LEN_EXTRA[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const unsigned short DIST_BASE[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577};
const unsigned char DIST_EXTRA[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

struct BitReader {
    const unsigned char* data;
    size_t size;
    size_t pos;      /* byte position */
    unsigned int bitbuf;
    int bitcnt;
    bool overrun;

    BitReader(const unsigned char* d, size_t s)
        : data(d), size(s), pos(0), bitbuf(0), bitcnt(0), overrun(false) {}

    int getbit() {
        while (bitcnt < 1) {
            if (pos >= size) { overrun = true; return -1; }
            bitbuf |= (unsigned int)data[pos++] << bitcnt;
            bitcnt += 8;
        }
        int b = (int)(bitbuf & 1u);
        bitbuf >>= 1;
        bitcnt--;
        return b;
    }

    int getbits(int need) {
        /* LSB-first, up to 16 bits at a time (DEFLATE needs at most 16) */
        long long val = 0;
        for (int i = 0; i < need; i++) {
            int b = getbit();
            if (b < 0) return -1;
            val |= ((long long)b) << i;
        }
        return (int)val;
    }

    void align_byte() {
        bitbuf = 0;
        bitcnt = 0;
    }
};

struct HuffTable {
    /* canonical Huffman decode: counts per length + symbols sorted by
     * (length, symbol); decode walks lengths 1..15 accumulating codes */
    unsigned short counts[16];
    unsigned short symbols[288];

    bool build(const unsigned char* lengths, int n) {
        memset(counts, 0, sizeof(counts));
        for (int i = 0; i < n; i++) {
            if (lengths[i] > 15) return false;
            counts[lengths[i]]++;
        }
        if (counts[0] == (unsigned short)n) return true; /* empty table (legal for distances) */
        /* check for an over-subscribed or incomplete set of codes */
        int left = 1;
        for (int len = 1; len <= 15; len++) {
            left <<= 1;
            left -= (int)counts[len];
            if (left < 0) return false; /* over-subscribed */
        }
        /* generate the symbol list sorted by (length, symbol) */
        unsigned short offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + counts[len];
        for (int sym = 0; sym < n; sym++) {
            if (lengths[sym]) symbols[offs[lengths[sym]]++] = (unsigned short)sym;
        }
        return true;
    }
};

int decode_sym(BitReader* br, const HuffTable* h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        int b = br->getbit();
        if (b < 0) return -1;
        code |= b;
        int count = (int)h->counts[len];
        if (code - first < count) {
            return (int)h->symbols[index + (code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1; /* ran out of codes */
}

bool inflate_raw(const unsigned char* in, size_t inlen, unsigned long long usize,
                 std::vector<unsigned char>* out, std::string* err) {
    BitReader br(in, inlen);
    out->clear();
    out->reserve((size_t)(usize < (1ull << 20) ? usize : (1ull << 20)) + 64);

    HuffTable lit, dist;
    unsigned char lens[320];

    while (true) {
        int bfinal = br.getbit();
        if (bfinal < 0) return fail(err, "deflate stream truncated (block header)");
        int btype = br.getbits(2);
        if (btype < 0) return fail(err, "deflate stream truncated (block type)");

        if (btype == 0) {
            /* stored block: skip to byte boundary, LEN/NLEN, raw copy */
            br.align_byte();
            if (br.pos + 4 > br.size) return fail(err, "deflate stored block header truncated");
            unsigned int len = rd_u16(br.data + br.pos);
            unsigned int nlen = rd_u16(br.data + br.pos + 2);
            br.pos += 4;
            if ((len ^ 0xFFFFu) != nlen) return fail(err, "deflate stored block LEN/NLEN mismatch");
            if (br.pos + len > br.size) return fail(err, "deflate stored block data truncated");
            if (out->size() + len > MAX_FILE_BYTES) return fail(err, "deflate output exceeds per-file budget");
            out->insert(out->end(), br.data + br.pos, br.data + br.pos + len);
            br.pos += len;
        } else if (btype == 1 || btype == 2) {
            if (btype == 1) {
                /* fixed Huffman tables */
                for (int i = 0; i <= 143; i++) lens[i] = 8;
                for (int i = 144; i <= 255; i++) lens[i] = 9;
                for (int i = 256; i <= 279; i++) lens[i] = 7;
                for (int i = 280; i <= 287; i++) lens[i] = 8;
                if (!lit.build(lens, 288)) return fail(err, "deflate fixed table error");
                for (int i = 0; i < 30; i++) lens[i] = 5;
                if (!dist.build(lens, 30)) return fail(err, "deflate fixed table error");
            } else {
                /* dynamic Huffman tables */
                int hlit = br.getbits(5);
                int hdist = br.getbits(5);
                int hclen = br.getbits(4);
                if (hlit < 0 || hdist < 0 || hclen < 0) {
                    return fail(err, "deflate dynamic header truncated");
                }
                int nlen = hlit + 257;
                int ndist = hdist + 1;
                int ncode = hclen + 4;
                if (nlen > 286 || ndist > 30) return fail(err, "deflate dynamic header out of range");
                static const unsigned char CLORDER[19] = {
                    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                unsigned char cllens[19];
                memset(cllens, 0, sizeof(cllens));
                for (int i = 0; i < ncode; i++) {
                    int v = br.getbits(3);
                    if (v < 0) return fail(err, "deflate code-length header truncated");
                    cllens[CLORDER[i]] = (unsigned char)v;
                }
                HuffTable cltab;
                if (!cltab.build(cllens, 19)) return fail(err, "deflate code-length table error");
                int idx = 0;
                while (idx < nlen + ndist) {
                    int sym = decode_sym(&br, &cltab);
                    if (sym < 0) return fail(err, "deflate code-length stream truncated");
                    if (sym < 16) {
                        lens[idx++] = (unsigned char)sym;
                    } else {
                        int rep, val;
                        if (sym == 16) {
                            if (idx == 0) return fail(err, "deflate repeat with no previous length");
                            val = lens[idx - 1];
                            int eb = br.getbits(2);
                            if (eb < 0) return fail(err, "deflate length repeat truncated");
                            rep = 3 + eb;
                        } else if (sym == 17) {
                            val = 0;
                            int eb = br.getbits(3);
                            if (eb < 0) return fail(err, "deflate length repeat truncated");
                            rep = 3 + eb;
                        } else {
                            val = 0;
                            int eb = br.getbits(7);
                            if (eb < 0) return fail(err, "deflate length repeat truncated");
                            rep = 11 + eb;
                        }
                        if (idx + rep > nlen + ndist) {
                            return fail(err, "deflate length repeat overruns table");
                        }
                        while (rep-- > 0) lens[idx++] = (unsigned char)val;
                    }
                }
                if (lens[256] == 0) return fail(err, "deflate dynamic block has no end-of-block code");
                if (!lit.build(lens, nlen)) return fail(err, "deflate literal table error");
                if (!dist.build(lens + nlen, ndist)) {
                    return fail(err, "deflate distance table error");
                }
            }

            /* decode the block body */
            while (true) {
                int sym = decode_sym(&br, &lit);
                if (sym < 0) return fail(err, "deflate stream truncated (literal code)");
                if (sym < 256) {
                    if (out->size() + 1 > MAX_FILE_BYTES) {
                        return fail(err, "deflate output exceeds per-file budget");
                    }
                    out->push_back((unsigned char)sym);
                } else if (sym == 256) {
                    break;
                } else {
                    if (sym > 285) return fail(err, "deflate invalid length symbol");
                    int li = sym - 257;
                    int eb = br.getbits(LEN_EXTRA[li]);
                    if (eb < 0) return fail(err, "deflate length extra bits truncated");
                    unsigned long long length = LEN_BASE[li] + (unsigned long long)eb;
                    int dsym = decode_sym(&br, &dist);
                    if (dsym < 0) return fail(err, "deflate stream truncated (distance code)");
                    if (dsym > 29) return fail(err, "deflate invalid distance symbol");
                    int deb = br.getbits(DIST_EXTRA[dsym]);
                    if (deb < 0) return fail(err, "deflate distance extra bits truncated");
                    unsigned long long distance = DIST_BASE[dsym] + (unsigned long long)deb;
                    if ((unsigned long long)distance > out->size()) {
                        return fail(err, "deflate distance reaches before output start");
                    }
                    if (out->size() + length > MAX_FILE_BYTES) {
                        return fail(err, "deflate output exceeds per-file budget");
                    }
                    size_t start = out->size() - (size_t)distance;
                    for (unsigned long long k = 0; k < length; k++) {
                        out->push_back((*out)[start + k]);
                    }
                }
            }
        } else {
            return fail(err, "deflate invalid block type (3)");
        }

        if (bfinal) break;
    }

    if (out->size() != (size_t)usize) {
        return fail(err, "deflate output size mismatch");
    }
    return true;
}

/* ---------------- entry-name safety (mirrors npm zip.js) ---------------- */

bool safe_entry_name(const std::string& raw, std::string* out, std::string* err) {
    std::string n;
    n.reserve(raw.size());
    for (char c : raw) {
        if (c == '\0') return fail(err, "unsafe zip entry (NUL byte): " + raw);
        n.push_back(c == '\\' ? '/' : c);
    }
    if (n.size() >= 2 && ((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= 'a' && n[0] <= 'z')) &&
        n[1] == ':') {
        return fail(err, "unsafe zip entry (drive path): " + raw);
    }
    if (!n.empty() && n[0] == '/') {
        return fail(err, "unsafe zip entry (absolute path): " + raw);
    }
    /* reject ".." path segments */
    size_t start = 0;
    while (start <= n.size()) {
        size_t end = n.find('/', start);
        if (end == std::string::npos) end = n.size();
        if (end - start == 2 && n[start] == '.' && n[start + 1] == '.') {
            return fail(err, "unsafe zip entry (traversal): " + raw);
        }
        if (end == n.size()) break;
        start = end + 1;
    }
    *out = n;
    return true;
}

} /* namespace */

/* ------------------------------------------------------------------ */
/* public entry point                                                  */
/* ------------------------------------------------------------------ */

extern "C" int mz_zip_extract(const char* zip_path, const char* dest_dir,
                              char* errbuf, size_t errcap) {
    std::string err;
    auto set_err = [&](const std::string& msg) {
        if (errbuf && errcap > 0) {
            snprintf(errbuf, errcap, "%s", msg.c_str());
        }
        (void)err;
    };

    FILE* f = fopen(zip_path, "rb");
    if (!f) {
        set_err(std::string("cannot open zip archive: ") + zip_path);
        return -1;
    }
    std::vector<unsigned char> buf;
    {
        struct stat st;
        if (fstat(fileno(f), &st) != 0 || st.st_size <= 0) {
            fclose(f);
            set_err("cannot read zip archive (empty or unreadable)");
            return -1;
        }
        if ((unsigned long long)st.st_size > MAX_FILE_BYTES) {
            fclose(f);
            set_err("zip archive exceeds the 64 MiB package budget");
            return -1;
        }
        buf.resize((size_t)st.st_size);
        if (fread(buf.data(), 1, buf.size(), f) != buf.size()) {
            fclose(f);
            set_err("zip archive read failed");
            return -1;
        }
        fclose(f);
    }

    const size_t n = buf.size();
    const unsigned char* d = buf.data();

    /* locate the End Of Central Directory record (scan the last 64 KiB) */
    if (n < 22) {
        set_err("not a ZIP archive (file too small)");
        return -1;
    }
    size_t eocd = 0;
    bool found = false;
    size_t scan_floor = n > 65557u ? n - 65557u : 0;
    for (size_t i = n - 22; ; i--) {
        if (rd_u32(d + i) == 0x06054b50u) { eocd = i; found = true; break; }
        if (i == scan_floor) break;
    }
    if (!found) {
        set_err("not a ZIP archive (no end-of-central-directory record)");
        return -1;
    }
    unsigned int total_entries = rd_u16(d + eocd + 10);
    unsigned int cd_size = rd_u32(d + eocd + 12);
    unsigned int cd_ofs = rd_u32(d + eocd + 16);
    if (cd_ofs == 0xFFFFFFFFu || cd_size == 0xFFFFFFFFu || total_entries == 0xFFFFu) {
        set_err("ZIP64 archives are not supported (packages stay below the 4 GiB line)");
        return -1;
    }
    if ((unsigned long long)cd_ofs + cd_size > n) {
        set_err("corrupt ZIP archive (central directory out of bounds)");
        return -1;
    }

    unsigned long long total_out = 0;
    for (unsigned int idx = 0; idx < total_entries; idx++) {
        if (idx >= MAX_ENTRIES) {
            set_err("zip archive exceeds the 4096-entry budget");
            return -1;
        }
        size_t p = (size_t)cd_ofs;
        if (p + 46 > n || rd_u32(d + p) != 0x02014b50u) {
            set_err("corrupt ZIP archive (bad central directory entry)");
            return -1;
        }
        unsigned int method = rd_u16(d + p + 10);
        unsigned int crc_expect = rd_u32(d + p + 16);
        unsigned long long csize = rd_u32(d + p + 20);
        unsigned long long usize = rd_u32(d + p + 24);
        unsigned int name_len = rd_u16(d + p + 28);
        unsigned int extra_len = rd_u16(d + p + 30);
        unsigned int comment_len = rd_u16(d + p + 32);
        unsigned int lho = rd_u32(d + p + 42);
        if (p + 46 + name_len > n) {
            set_err("corrupt ZIP archive (entry name out of bounds)");
            return -1;
        }
        std::string raw_name((const char*)d + p + 46, name_len);
        p += 46 + name_len + extra_len + comment_len; /* next entry */
        cd_ofs = (unsigned int)p;
        if (cd_ofs == 0xFFFFFFFFu) {
            set_err("ZIP64 archives are not supported");
            return -1;
        }

        std::string name;
        if (!safe_entry_name(raw_name, &name, &err)) {
            set_err(err);
            return -1;
        }

        bool is_dir_entry = !name.empty() && name[name.size() - 1] == '/';
        if (!is_dir_entry) {
            if (usize > MAX_FILE_BYTES) {
                set_err("zip entry too large: " + name);
                return -1;
            }
            total_out += usize;
            if (total_out > MAX_TOTAL_BYTES) {
                set_err("zip archive exceeds the 128 MiB total size budget");
                return -1;
            }
        }

        if (is_dir_entry) {
            std::string dir = dest_dir;
            if (!name.empty()) dir += "/" + name.substr(0, name.size() - 1);
            if (!mkdirs(dir)) {
                set_err("cannot create zip directory: " + name);
                return -1;
            }
            continue;
        }

        /* locate the entry payload via its local header */
        if ((unsigned long long)lho + 30 > n || rd_u32(d + lho) != 0x04034b50u) {
            set_err("corrupt ZIP archive (bad local header for " + name + ")");
            return -1;
        }
        unsigned int lh_name = rd_u16(d + lho + 26);
        unsigned int lh_extra = rd_u16(d + lho + 28);
        size_t data_ofs = (size_t)lho + 30 + lh_name + lh_extra;
        if (data_ofs + csize > n) {
            set_err("corrupt ZIP archive (entry data out of bounds for " + name + ")");
            return -1;
        }

        std::vector<unsigned char> content;
        if (method == 0) {
            if (csize != usize) {
                set_err("corrupt ZIP archive (stored size mismatch for " + name + ")");
                return -1;
            }
            content.assign(d + data_ofs, d + data_ofs + csize);
        } else if (method == 8) {
            err.clear();
            if (!inflate_raw(d + data_ofs, (size_t)csize, usize, &content, &err)) {
                set_err("deflate failed for " + name + ": " + err);
                return -1;
            }
        } else {
            set_err("unsupported zip compression method " + std::to_string(method) +
                    " for " + name);
            return -1;
        }

        if (content.size() != (size_t)usize) {
            set_err("zip entry size mismatch for " + name);
            return -1;
        }
        if (crc_expect != 0 &&
            crc32_update(0, content.data(), content.size()) != crc_expect) {
            set_err("zip CRC mismatch for " + name);
            return -1;
        }

        std::string dest = std::string(dest_dir) + "/" + name;
        size_t slash = dest.rfind('/');
        if (slash != std::string::npos && !mkdirs(dest.substr(0, slash))) {
            set_err("cannot create parent directory for " + name);
            return -1;
        }
        FILE* of = fopen(dest.c_str(), "wb");
        if (!of) {
            set_err("cannot write zip entry: " + dest);
            return -1;
        }
        size_t wrote = content.empty() ? 0 : fwrite(content.data(), 1, content.size(), of);
        fclose(of);
        if (wrote != content.size()) {
            set_err("short write for zip entry: " + dest);
            return -1;
        }
    }

    return 0;
}
