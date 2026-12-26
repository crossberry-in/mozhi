# Native evolution — stage2

Platform: `Linux-5.10.134-013.15.kangaroo.al8.x86_64-x86_64-with-glibc2.41`

Verification chain: interp == C at <=10M; at 50M/100M the verified C
output anchors native and VM. Rows show median wall time; spills are
backend-reported spill slots; Bin bytes is the emitted .s size.

| Workload | N | Engine | Median ms | Spills | Bin bytes |
| --- | ---: | --- | ---: | ---: | ---: |
| arithmetic | 0 | interp | 3.089 |  |  |
| arithmetic | 0 | c | 0.342 |  |  |
| arithmetic | 0 | python | 11.090 |  |  |
| arithmetic | 0 | native-O0 | 0.328 | 17 | 2239 |
| arithmetic | 0 | native-O1 | 0.321 | 13 | 1920 |
| arithmetic | 0 | native-O2 | 0.318 | 13 | 1920 |
| arithmetic | 0 | native-O3 | 0.333 | 13 | 1920 |
| arithmetic | 1000000 | interp | 103.132 |  |  |
| arithmetic | 1000000 | c | 1.215 |  |  |
| arithmetic | 1000000 | python | 119.183 |  |  |
| arithmetic | 1000000 | native-O0 | 8.066 | 17 | 2245 |
| arithmetic | 1000000 | native-O1 | 5.353 | 13 | 1926 |
| arithmetic | 1000000 | native-O2 | 5.246 | 13 | 1926 |
| arithmetic | 1000000 | native-O3 | 5.334 | 13 | 1926 |
| arithmetic | 1000000 | vm | 182.454 |  |  |
| arithmetic | 10000000 | interp | 1064.261 |  |  |
| arithmetic | 10000000 | c | 9.130 |  |  |
| arithmetic | 10000000 | python | 1155.476 |  |  |
| arithmetic | 10000000 | native-O0 | 76.699 | 17 | 2246 |
| arithmetic | 10000000 | native-O1 | 49.189 | 13 | 1927 |
| arithmetic | 10000000 | native-O2 | 49.226 | 13 | 1927 |
| arithmetic | 10000000 | native-O3 | 49.218 | 13 | 1927 |
| arithmetic | 10000000 | vm | 1821.985 |  |  |
| arithmetic | 50000000 | interp | 5128.028 |  |  |
| arithmetic | 50000000 | c | 44.166 |  |  |
| arithmetic | 50000000 | native-O0 | 380.423 | 17 | 2246 |
| arithmetic | 50000000 | native-O1 | 243.663 | 13 | 1927 |
| arithmetic | 50000000 | native-O2 | 249.293 | 13 | 1927 |
| arithmetic | 50000000 | native-O3 | 249.188 | 13 | 1927 |
| arithmetic | 50000000 | vm | 9173.200 |  |  |
| arithmetic | 100000000 | interp | 10164.364 |  |  |
| arithmetic | 100000000 | c | 86.884 |  |  |
| arithmetic | 100000000 | native-O0 | 769.482 | 17 | 2247 |
| arithmetic | 100000000 | native-O1 | 493.395 | 13 | 1928 |
| arithmetic | 100000000 | native-O2 | 505.879 | 13 | 1928 |
| arithmetic | 100000000 | native-O3 | 486.155 | 13 | 1928 |
| lcg | 0 | interp | 3.573 |  |  |
| lcg | 0 | c | 0.338 |  |  |
| lcg | 0 | python | 11.780 |  |  |
| lcg | 0 | native-O0 | 0.360 | 15 | 2127 |
| lcg | 0 | native-O1 | 0.334 | 12 | 1860 |
| lcg | 0 | native-O2 | 0.343 | 12 | 1860 |
| lcg | 0 | native-O3 | 0.345 | 12 | 1860 |
| lcg | 1000000 | interp | 89.398 |  |  |
| lcg | 1000000 | c | 1.482 |  |  |
| lcg | 1000000 | python | 194.607 |  |  |
| lcg | 1000000 | native-O0 | 16.834 | 15 | 2133 |
| lcg | 1000000 | native-O1 | 13.184 | 12 | 1866 |
| lcg | 1000000 | native-O2 | 13.158 | 12 | 1866 |
| lcg | 1000000 | native-O3 | 13.168 | 12 | 1866 |
| lcg | 1000000 | vm | 165.477 |  |  |
| lcg | 10000000 | interp | 888.451 |  |  |
| lcg | 10000000 | c | 11.746 |  |  |
| lcg | 10000000 | python | 1801.675 |  |  |
| lcg | 10000000 | native-O0 | 165.083 | 15 | 2134 |
| lcg | 10000000 | native-O1 | 127.865 | 12 | 1867 |
| lcg | 10000000 | native-O2 | 127.672 | 12 | 1867 |
| lcg | 10000000 | native-O3 | 127.854 | 12 | 1867 |
| lcg | 10000000 | vm | 1653.067 |  |  |
| lcg | 50000000 | interp | 4292.142 |  |  |
| lcg | 50000000 | c | 56.454 |  |  |
| lcg | 50000000 | native-O0 | 827.736 | 15 | 2134 |
| lcg | 50000000 | native-O1 | 642.211 | 12 | 1867 |
| lcg | 50000000 | native-O2 | 636.859 | 12 | 1867 |
| lcg | 50000000 | native-O3 | 647.379 | 12 | 1867 |
| lcg | 50000000 | vm | 8304.996 |  |  |
| lcg | 100000000 | interp | 8726.082 |  |  |
| lcg | 100000000 | c | 112.697 |  |  |
| lcg | 100000000 | native-O0 | 1631.623 | 15 | 2135 |
| lcg | 100000000 | native-O1 | 1283.838 | 12 | 1868 |
| lcg | 100000000 | native-O2 | 1290.887 | 12 | 1868 |
| lcg | 100000000 | native-O3 | 1271.646 | 12 | 1868 |
| fibonacci | 0 | interp | 24.206 |  |  |
| fibonacci | 0 | c | 0.419 |  |  |
| fibonacci | 0 | python | 18.036 |  |  |
| fibonacci | 0 | native-O0 | 0.807 | 10 | 2111 |
| fibonacci | 0 | native-O1 | 0.749 | 7 | 1816 |
| fibonacci | 0 | native-O2 | 0.761 | 7 | 1816 |
| fibonacci | 0 | native-O3 | 0.769 | 7 | 1816 |
| fibonacci | 1000000 | interp | 22.788 |  |  |
| fibonacci | 1000000 | c | 0.412 |  |  |
| fibonacci | 1000000 | python | 18.008 |  |  |
| fibonacci | 1000000 | native-O0 | 0.814 | 10 | 2111 |
| fibonacci | 1000000 | native-O1 | 0.756 | 7 | 1816 |
| fibonacci | 1000000 | native-O2 | 0.753 | 7 | 1816 |
| fibonacci | 1000000 | native-O3 | 0.752 | 7 | 1816 |
| fibonacci | 1000000 | vm | 81.709 |  |  |
| fibonacci | 10000000 | interp | 23.609 |  |  |
| fibonacci | 10000000 | c | 0.429 |  |  |
| fibonacci | 10000000 | python | 18.131 |  |  |
| fibonacci | 10000000 | native-O0 | 0.823 | 10 | 2111 |
| fibonacci | 10000000 | native-O1 | 0.763 | 7 | 1816 |
| fibonacci | 10000000 | native-O2 | 0.792 | 7 | 1816 |
| fibonacci | 10000000 | native-O3 | 0.759 | 7 | 1816 |
| fibonacci | 10000000 | vm | 81.053 |  |  |
| fibonacci | 50000000 | interp | 24.201 |  |  |
| fibonacci | 50000000 | c | 0.428 |  |  |
| fibonacci | 50000000 | native-O0 | 0.855 | 10 | 2111 |
| fibonacci | 50000000 | native-O1 | 0.778 | 7 | 1816 |
| fibonacci | 50000000 | native-O2 | 1.767 | 7 | 1816 |
| fibonacci | 50000000 | native-O3 | 1.356 | 7 | 1816 |
| fibonacci | 50000000 | vm | 82.858 |  |  |
| fibonacci | 100000000 | interp | 24.101 |  |  |
| fibonacci | 100000000 | c | 0.486 |  |  |
| fibonacci | 100000000 | native-O0 | 1.163 | 10 | 2111 |
| fibonacci | 100000000 | native-O1 | 0.758 | 7 | 1816 |
| fibonacci | 100000000 | native-O2 | 0.837 | 7 | 1816 |
| fibonacci | 100000000 | native-O3 | 0.759 | 7 | 1816 |
| calls | 0 | interp | 2.464 |  |  |
| calls | 0 | c | 0.316 |  |  |
| calls | 0 | python | 11.081 |  |  |
| calls | 0 | native-O0 | 0.323 | 25 | 3208 |
| calls | 0 | native-O1 | 0.333 | 16 | 2621 |
| calls | 0 | native-O2 | 0.360 | 16 | 2621 |
| calls | 0 | native-O3 | 0.316 | 16 | 2621 |
| calls | 1000000 | interp | 261.811 |  |  |
| calls | 1000000 | c | 1.907 |  |  |
| calls | 1000000 | python | 242.951 |  |  |
| calls | 1000000 | native-O0 | 9.146 | 25 | 3214 |
| calls | 1000000 | native-O1 | 6.598 | 16 | 2627 |
| calls | 1000000 | native-O2 | 6.641 | 16 | 2627 |
| calls | 1000000 | native-O3 | 6.637 | 16 | 2627 |
| calls | 1000000 | vm | 790.726 |  |  |
| calls | 10000000 | interp | 2649.577 |  |  |
| calls | 10000000 | c | 16.214 |  |  |
| calls | 10000000 | python | 2229.620 |  |  |
| calls | 10000000 | native-O0 | 89.445 | 25 | 3215 |
| calls | 10000000 | native-O1 | 62.574 | 16 | 2628 |
| calls | 10000000 | native-O2 | 63.506 | 16 | 2628 |
| calls | 10000000 | native-O3 | 63.433 | 16 | 2628 |
| calls | 10000000 | vm | 7827.634 |  |  |
| calls | 50000000 | interp | 12998.229 |  |  |
| calls | 50000000 | c | 74.145 |  |  |
| calls | 50000000 | native-O0 | 438.652 | 25 | 3215 |
| calls | 50000000 | native-O1 | 314.961 | 16 | 2628 |
| calls | 50000000 | native-O2 | 321.231 | 16 | 2628 |
| calls | 50000000 | native-O3 | 318.074 | 16 | 2628 |
| calls | 50000000 | vm | 39143.330 |  |  |
| calls | 100000000 | c | 148.315 |  |  |
| calls | 100000000 | native-O0 | 881.201 | 25 | 3216 |
| calls | 100000000 | native-O1 | 647.685 | 16 | 2629 |
| calls | 100000000 | native-O2 | 637.712 | 16 | 2629 |
| calls | 100000000 | native-O3 | 620.449 | 16 | 2629 |
| startup | 0 | interp | 3.287 |  |  |
| startup | 0 | c | 0.309 |  |  |
| startup | 0 | python | 10.631 |  |  |
| startup | 0 | native-O0 | 0.305 | 0 | 639 |
| startup | 0 | native-O1 | 0.301 | 0 | 628 |
| startup | 0 | native-O2 | 0.302 | 0 | 628 |
| startup | 0 | native-O3 | 0.302 | 0 | 628 |
| startup | 1000000 | interp | 2.401 |  |  |
| startup | 1000000 | c | 0.313 |  |  |
| startup | 1000000 | python | 10.651 |  |  |
| startup | 1000000 | native-O0 | 0.323 | 0 | 639 |
| startup | 1000000 | native-O1 | 0.307 | 0 | 628 |
| startup | 1000000 | native-O2 | 0.310 | 0 | 628 |
| startup | 1000000 | native-O3 | 0.317 | 0 | 628 |
| startup | 1000000 | vm | 0.549 |  |  |
| startup | 10000000 | interp | 2.404 |  |  |
| startup | 10000000 | c | 0.313 |  |  |
| startup | 10000000 | python | 11.118 |  |  |
| startup | 10000000 | native-O0 | 0.317 | 0 | 639 |
| startup | 10000000 | native-O1 | 0.318 | 0 | 628 |
| startup | 10000000 | native-O2 | 0.323 | 0 | 628 |
| startup | 10000000 | native-O3 | 0.335 | 0 | 628 |
| startup | 10000000 | vm | 0.502 |  |  |
| startup | 50000000 | interp | 2.439 |  |  |
| startup | 50000000 | c | 0.338 |  |  |
| startup | 50000000 | native-O0 | 0.342 | 0 | 639 |
| startup | 50000000 | native-O1 | 0.335 | 0 | 628 |
| startup | 50000000 | native-O2 | 0.342 | 0 | 628 |
| startup | 50000000 | native-O3 | 0.341 | 0 | 628 |
| startup | 50000000 | vm | 0.516 |  |  |
| startup | 100000000 | interp | 2.321 |  |  |
| startup | 100000000 | c | 0.335 |  |  |
| startup | 100000000 | native-O0 | 0.329 | 0 | 639 |
| startup | 100000000 | native-O1 | 0.332 | 0 | 628 |
| startup | 100000000 | native-O2 | 0.942 | 0 | 628 |
| startup | 100000000 | native-O3 | 0.325 | 0 | 628 |
