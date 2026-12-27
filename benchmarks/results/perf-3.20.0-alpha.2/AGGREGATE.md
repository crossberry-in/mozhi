# 3.20.0-alpha.2 benchmark aggregate (4 suite runs × 31 reps per label)

Machine: Linux 5.10.134 x86_64 2 vCPU sandbox (same container for all
runs). Binaries: alpha.1 = tag v3.20.0-alpha.1 build (sha256 8e36e9be…),
alpha.2 = release/3.20.0-alpha.2 build (24f5a7a2…). The two builds are
BYTE-IDENTICAL except the embedded version string: a control build of
the alpha.1 sources with only the version stamp edited produced a
byte-for-byte match with the alpha.2 binary (same SHA256), so the
runtime code is unchanged by design.

Median-of-medians across 4 independent suite runs (124 verified reps per
label per binary), deltas alpha.2 vs alpha.1:

| workload | alpha.1 | alpha.2 | Δ median-of-medians | min-of-mins Δ |
|---|---|---|---|---|
| startup | 2.175 | 2.222 | +2.2% | +1.0% |
| int_arith | 46.409 | 46.741 | +0.7% | +0.3% |
| loop100k | 6.679 | 6.715 | +0.5% | −0.2% |
| loop1m | 45.644 | 45.430 | −0.5% | −0.7% |
| funcalls | 34.474 | 34.370 | −0.3% | −0.2% |
| strings | 6.850 | 6.802 | −0.7% | −0.4% |
| jsonops | 7.144 | 7.142 | −0.0% | +0.7% |
| fileio | 12.729 | 12.866 | +1.1% | −0.6% |
| pkg_build | 2.436 | 2.496 | +2.5% | +6.5%* |
| pkg_verify | 2.271 | 2.302 | +1.4% | +6.5%* |
| test_exec | 2.984 | 2.934 | −1.7% | +5.3%* |

All deltas within noise (±2.5% medians, mixed signs). *pkg/test
min-of-mins deltas are dominated by fs-metadata noise bursts on the
shared container; the byte-identical-build control bounds any real
startup/compute delta to zero.

Measurement notes (transparency):
1. A first comparison round measured alpha.2 startup +16% and strings
   +30%. Investigation: strings was a load burst (α sd 1.47 vs 0.07);
   startup tracked the BINARY PATH (deep build tree vs flat dir), not
   code — the same alpha.2 bytes at a flat path measured 1.951 ms vs
   alpha.1's 1.963 ms, while the identical bytes at the deep path
   measured 2.085 ms.
2. Final record therefore uses flat paths for both binaries and the
   4-run aggregate; raw per-run JSONs are committed alongside.
