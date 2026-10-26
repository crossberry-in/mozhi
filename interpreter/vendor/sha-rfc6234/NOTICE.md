# Vendored: RFC 6234 reference code

Source: https://www.rfc-editor.org/rfc/rfc6234.txt (extracted verbatim from
the RFC text, sections 8.1-8.4, 2026-10-26).

Files: sha.h, sha-private.h, sha1.c, sha224-256.c, sha384-512.c, usha.c,
hmac.c, hkdf.c.

Provenance: IETF reference implementations of SHA-1, SHA-224/256,
SHA-384/512, HMAC-SHA and HKDF (originally RFC 4634). Each file carries its
own terms-of-use header (BSD-style, IETF Trust). This vendored copy is
pinned and unmodified except for whitespace/page-break artifacts of the RFC
text format.

Rationale: the Mozhi project does not implement cryptographic primitives
from scratch. These reference sources back the `hash` native module
(sha1, sha256, hmac, hkdf) used by mz-jwt, mz-cryptography and the
websockets handshake.
