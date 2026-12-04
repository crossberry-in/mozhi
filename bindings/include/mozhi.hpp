// mozhi.hpp — minimal C++17 RAII wrapper over the Mozhi C host API (mozhi.h).
//
// Every method maps onto a tested C ABI call; nothing here opens new runtime
// surface. Compilation of .mz source happens in the CLI (mz build), so a
// Runtime loads verified .mzx packages — attempting to load source text is an
// error, reported through Result::error().
//
// Ownership: the wrapper owns the mz_runtime handle and frees it in its
// destructor. Copies are deleted; moving is supported. Run results own their
// output bytes. Exceptions are not used; errors travel in Result.
#ifndef MOZHI_HPP
#define MOZHI_HPP

#include "mozhi.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace mozhi {

class Result {
public:
    Result() = default;
    explicit Result(std::string output) : output_(std::move(output)) {}
    explicit Result(int status, std::string error)
        : status_(status), error_(std::move(error)) {}

    bool ok() const { return status_ == 0; }
    /* 0 ok, 2 output buffer was too small (execution already happened). */
    int status() const { return status_; }
    const std::string& error() const { return error_; }
    const std::string& output() const { return output_; }

private:
    int status_ = 0;
    std::string output_;
    std::string error_;
};

class Runtime {
public:
    Runtime() = default;
    ~Runtime() { reset(); }

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    Runtime(Runtime&& other) noexcept { steal(other); }
    Runtime& operator=(Runtime&& other) noexcept {
        if (this != &other) {
            reset();
            steal(other);
        }
        return *this;
    }

    /* True when a verified package is loaded and ready to run. */
    bool loaded() const { return rt_ != nullptr; }

    /* Load a MZX package from memory. */
    bool load(const uint8_t* data, size_t len) {
        reset();
        char err[256] = {0};
        rt_ = mz_runtime_new(data, len, err, sizeof err);
        if (!rt_) {
            error_ = err;
            return false;
        }
        error_.clear();
        return true;
    }

    /* Load a MZX package from a file (binary, exact bytes). */
    bool load_file(const std::string& path) {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) {
            reset();
            error_ = "cannot open " + path;
            return false;
        }
        std::vector<uint8_t> bytes;
        uint8_t buf[8192];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) bytes.insert(bytes.end(), buf, buf + n);
        bool eof = std::feof(f) != 0;
        std::fclose(f);
        if (!eof) {
            reset();
            error_ = "read error on " + path;
            return false;
        }
        return load(bytes.data(), bytes.size());
    }

    /* Run the loaded package entrypoint. Returns a Result with all stdout. */
    Result run() {
        if (!rt_) return Result(1, error_.empty() ? "no package loaded" : error_);
        char err[256] = {0};
        std::string out;
        size_t required = 0;
        int rc = mz_runtime_run(rt_, nullptr, 0, &required, err, sizeof err);
        if (rc == 2 && required > 0) {
            out.resize(required);
            rc = mz_runtime_run(rt_, reinterpret_cast<uint8_t*>(out.data()),
                                out.size(), &required, err, sizeof err);
        }
        if (rc != 0) return Result(rc, err);
        return Result(out);
    }

    /* Convenience: load a .mzx file then run it. */
    Result execute_file(const std::string& path) {
        if (!load_file(path)) return Result(1, error_);
        return run();
    }

    const std::string& last_error() const { return error_; }

    void reset() {
        if (rt_) {
            mz_runtime_free(rt_);
            rt_ = nullptr;
        }
    }

private:
    void steal(Runtime& other) {
        rt_ = std::exchange(other.rt_, nullptr);
        error_ = std::move(other.error_);
    }
    mz_runtime* rt_ = nullptr;
    std::string error_;
};

/* Runtime ABI the linked library implements (compare with `mz inspect`). */
inline uint32_t abi_version() { return mz_runtime_abi_version(); }

} // namespace mozhi

#endif /* MOZHI_HPP */
