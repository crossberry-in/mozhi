# Native evolution — final

Platform: `Linux-5.10.134-013.15.kangaroo.al8.x86_64-x86_64-with-glibc2.41`

Verification chain: interp == C at <=10M; at 50M/100M the verified C
output anchors native and VM. Rows show median wall time; spills are
backend-reported spill slots; Bin bytes is the emitted .s size.

| Workload | N | Engine | Median ms | Spills | Bin bytes |
| --- | ---: | --- | ---: | ---: | ---: |
| arithmetic | 0 | interp | 2.927 |  |  |
| arithmetic | 0 | c | 0.324 |  |  |
| arithmetic | 0 | python | 11.145 |  |  |
| arithmetic | 0 | native-O0 | 0.343 | 16 | 2159 |
| arithmetic | 0 | native-O1 | 0.327 | 11 | 1855 |
| arithmetic | 0 | native-O2 | 0.337 | 11 | 1855 |
| arithmetic | 0 | native-O3 | 0.339 | 10 | 1804 |
| arithmetic | 1000000 | interp | 103.968 |  |  |
| arithmetic | 1000000 | c | 1.409 |  |  |
| arithmetic | 1000000 | python | 119.477 |  |  |
| arithmetic | 1000000 | native-O0 | 6.598 | 16 | 2165 |
| arithmetic | 1000000 | native-O1 | 3.778 | 11 | 1861 |
| arithmetic | 1000000 | native-O2 | 3.810 | 11 | 1861 |
| arithmetic | 1000000 | native-O3 | 3.393 | 13 | 3685 |
| arithmetic | 1000000 | vm | 182.216 |  |  |
| arithmetic | 10000000 | interp | 1022.499 |  |  |
| arithmetic | 10000000 | c | 9.042 |  |  |
| arithmetic | 10000000 | python | 1132.357 |  |  |
| arithmetic | 10000000 | native-O0 | 63.324 | 16 | 2166 |
| arithmetic | 10000000 | native-O1 | 34.789 | 11 | 1862 |
| arithmetic | 10000000 | native-O2 | 34.767 | 11 | 1862 |
| arithmetic | 10000000 | native-O3 | 28.421 | 13 | 3687 |
| arithmetic | 10000000 | vm | 1853.733 |  |  |
| arithmetic | 50000000 | interp | 5046.404 |  |  |
| arithmetic | 50000000 | c | 43.439 |  |  |
| arithmetic | 50000000 | native-O0 | 310.951 | 16 | 2166 |
| arithmetic | 50000000 | native-O1 | 174.386 | 11 | 1862 |
| arithmetic | 50000000 | native-O2 | 180.916 | 11 | 1862 |
| arithmetic | 50000000 | native-O3 | 140.559 | 13 | 3688 |
| arithmetic | 50000000 | vm | 9183.581 |  |  |
| arithmetic | 100000000 | interp | 10249.440 |  |  |
| arithmetic | 100000000 | c | 86.905 |  |  |
| arithmetic | 100000000 | native-O0 | 627.628 | 16 | 2167 |
| arithmetic | 100000000 | native-O1 | 346.582 | 11 | 1863 |
| arithmetic | 100000000 | native-O2 | 346.003 | 11 | 1863 |
| arithmetic | 100000000 | native-O3 | 280.586 | 13 | 3689 |
| lcg | 0 | interp | 3.130 |  |  |
| lcg | 0 | c | 0.333 |  |  |
| lcg | 0 | python | 11.400 |  |  |
| lcg | 0 | native-O0 | 0.356 | 14 | 2047 |
| lcg | 0 | native-O1 | 0.329 | 10 | 1797 |
| lcg | 0 | native-O2 | 0.327 | 10 | 1797 |
| lcg | 0 | native-O3 | 0.329 | 9 | 1746 |
| lcg | 1000000 | interp | 89.105 |  |  |
| lcg | 1000000 | c | 1.463 |  |  |
| lcg | 1000000 | python | 189.954 |  |  |
| lcg | 1000000 | native-O0 | 15.312 | 14 | 2053 |
| lcg | 1000000 | native-O1 | 11.395 | 10 | 1803 |
| lcg | 1000000 | native-O2 | 11.372 | 10 | 1803 |
| lcg | 1000000 | native-O3 | 7.182 | 12 | 3348 |
| lcg | 1000000 | vm | 164.167 |  |  |
| lcg | 10000000 | interp | 860.328 |  |  |
| lcg | 10000000 | c | 11.788 |  |  |
| lcg | 10000000 | python | 1797.228 |  |  |
| lcg | 10000000 | native-O0 | 149.435 | 14 | 2054 |
| lcg | 10000000 | native-O1 | 110.266 | 10 | 1804 |
| lcg | 10000000 | native-O2 | 110.232 | 10 | 1804 |
| lcg | 10000000 | native-O3 | 68.560 | 12 | 3350 |
| lcg | 10000000 | vm | 1659.775 |  |  |
| lcg | 50000000 | interp | 4332.767 |  |  |
| lcg | 50000000 | c | 56.572 |  |  |
| lcg | 50000000 | native-O0 | 759.865 | 14 | 2054 |
| lcg | 50000000 | native-O1 | 554.156 | 10 | 1804 |
| lcg | 50000000 | native-O2 | 548.881 | 10 | 1804 |
| lcg | 50000000 | native-O3 | 340.693 | 12 | 3351 |
| lcg | 50000000 | vm | 8249.643 |  |  |
| lcg | 100000000 | interp | 8648.123 |  |  |
| lcg | 100000000 | c | 112.404 |  |  |
| lcg | 100000000 | native-O0 | 1499.915 | 14 | 2055 |
| lcg | 100000000 | native-O1 | 1097.575 | 10 | 1805 |
| lcg | 100000000 | native-O2 | 1111.769 | 10 | 1805 |
| lcg | 100000000 | native-O3 | 684.959 | 12 | 3352 |
| fibonacci | 0 | interp | 24.549 |  |  |
| fibonacci | 0 | c | 0.438 |  |  |
| fibonacci | 0 | python | 18.141 |  |  |
| fibonacci | 0 | native-O0 | 0.918 | 8 | 2058 |
| fibonacci | 0 | native-O1 | 0.753 | 6 | 1772 |
| fibonacci | 0 | native-O2 | 0.749 | 6 | 1772 |
| fibonacci | 0 | native-O3 | 0.764 | 6 | 1772 |
| fibonacci | 1000000 | interp | 22.652 |  |  |
| fibonacci | 1000000 | c | 0.413 |  |  |
| fibonacci | 1000000 | python | 18.064 |  |  |
| fibonacci | 1000000 | native-O0 | 0.827 | 8 | 2058 |
| fibonacci | 1000000 | native-O1 | 0.779 | 6 | 1772 |
| fibonacci | 1000000 | native-O2 | 0.748 | 6 | 1772 |
| fibonacci | 1000000 | native-O3 | 0.807 | 6 | 1772 |
| fibonacci | 1000000 | vm | 81.019 |  |  |
| fibonacci | 10000000 | interp | 23.609 |  |  |
| fibonacci | 10000000 | c | 0.416 |  |  |
| fibonacci | 10000000 | python | 18.163 |  |  |
| fibonacci | 10000000 | native-O0 | 0.832 | 8 | 2058 |
| fibonacci | 10000000 | native-O1 | 0.760 | 6 | 1772 |
| fibonacci | 10000000 | native-O2 | 0.776 | 6 | 1772 |
| fibonacci | 10000000 | native-O3 | 0.772 | 6 | 1772 |
| fibonacci | 10000000 | vm | 80.976 |  |  |
| fibonacci | 50000000 | interp | 23.709 |  |  |
| fibonacci | 50000000 | c | 0.431 |  |  |
| fibonacci | 50000000 | native-O0 | 0.836 | 8 | 2058 |
| fibonacci | 50000000 | native-O1 | 0.772 | 6 | 1772 |
| fibonacci | 50000000 | native-O2 | 0.764 | 6 | 1772 |
| fibonacci | 50000000 | native-O3 | 0.773 | 6 | 1772 |
| fibonacci | 50000000 | vm | 80.952 |  |  |
| fibonacci | 100000000 | interp | 23.023 |  |  |
| fibonacci | 100000000 | c | 0.422 |  |  |
| fibonacci | 100000000 | native-O0 | 0.838 | 8 | 2058 |
| fibonacci | 100000000 | native-O1 | 0.796 | 6 | 1772 |
| fibonacci | 100000000 | native-O2 | 0.767 | 6 | 1772 |
| fibonacci | 100000000 | native-O3 | 0.775 | 6 | 1772 |
| calls | 0 | interp | 2.471 |  |  |
| calls | 0 | c | 0.322 |  |  |
| calls | 0 | python | 11.194 |  |  |
| calls | 0 | native-O0 | 0.331 | 23 | 3122 |
| calls | 0 | native-O1 | 0.322 | 13 | 2511 |
| calls | 0 | native-O2 | 0.326 | 13 | 2511 |
| calls | 0 | native-O3 | 0.322 | 12 | 2460 |
| calls | 1000000 | interp | 262.001 |  |  |
| calls | 1000000 | c | 1.815 |  |  |
| calls | 1000000 | python | 232.243 |  |  |
| calls | 1000000 | native-O0 | 9.500 | 23 | 3128 |
| calls | 1000000 | native-O1 | 6.009 | 13 | 2517 |
| calls | 1000000 | native-O2 | 6.027 | 13 | 2517 |
| calls | 1000000 | native-O3 | 5.981 | 15 | 3874 |
| calls | 1000000 | vm | 792.216 |  |  |
| calls | 10000000 | interp | 2573.456 |  |  |
| calls | 10000000 | c | 15.637 |  |  |
| calls | 10000000 | python | 2212.853 |  |  |
| calls | 10000000 | native-O0 | 92.107 | 23 | 3129 |
| calls | 10000000 | native-O1 | 58.292 | 13 | 2518 |
| calls | 10000000 | native-O2 | 57.552 | 13 | 2518 |
| calls | 10000000 | native-O3 | 56.538 | 15 | 3876 |
| calls | 10000000 | vm | 7889.324 |  |  |
| calls | 50000000 | interp | 13040.102 |  |  |
| calls | 50000000 | c | 78.579 |  |  |
| calls | 50000000 | native-O0 | 452.125 | 23 | 3129 |
| calls | 50000000 | native-O1 | 285.841 | 13 | 2518 |
| calls | 50000000 | native-O2 | 286.253 | 13 | 2518 |
| calls | 50000000 | native-O3 | 281.260 | 15 | 3877 |
| calls | 50000000 | vm | 39506.780 |  |  |
| calls | 100000000 | c | 149.243 |  |  |
| calls | 100000000 | native-O0 | 914.217 | 23 | 3130 |
| calls | 100000000 | native-O1 | 567.506 | 13 | 2519 |
| calls | 100000000 | native-O2 | 569.728 | 13 | 2519 |
| calls | 100000000 | native-O3 | 562.606 | 15 | 3878 |
| startup | 0 | interp | 3.305 |  |  |
| startup | 0 | c | 0.308 |  |  |
| startup | 0 | python | 11.675 |  |  |
| startup | 0 | native-O0 | 0.337 | 0 | 646 |
| startup | 0 | native-O1 | 0.314 | 0 | 563 |
| startup | 0 | native-O2 | 1.150 | 0 | 563 |
| startup | 0 | native-O3 | 0.337 | 0 | 563 |
| startup | 1000000 | interp | 2.775 |  |  |
| startup | 1000000 | c | 0.346 |  |  |
| startup | 1000000 | python | 12.061 |  |  |
| startup | 1000000 | native-O0 | 0.337 | 0 | 646 |
| startup | 1000000 | native-O1 | 0.320 | 0 | 563 |
| startup | 1000000 | native-O2 | 0.400 | 0 | 563 |
| startup | 1000000 | native-O3 | 0.324 | 0 | 563 |
| startup | 1000000 | vm | 0.523 |  |  |
| startup | 10000000 | interp | 2.428 |  |  |
| startup | 10000000 | c | 0.312 |  |  |
| startup | 10000000 | python | 11.284 |  |  |
| startup | 10000000 | native-O0 | 0.310 | 0 | 646 |
| startup | 10000000 | native-O1 | 0.304 | 0 | 563 |
| startup | 10000000 | native-O2 | 0.301 | 0 | 563 |
| startup | 10000000 | native-O3 | 0.321 | 0 | 563 |
| startup | 10000000 | vm | 0.523 |  |  |
| startup | 50000000 | interp | 2.506 |  |  |
| startup | 50000000 | c | 0.337 |  |  |
| startup | 50000000 | native-O0 | 0.345 | 0 | 646 |
| startup | 50000000 | native-O1 | 0.326 | 0 | 563 |
| startup | 50000000 | native-O2 | 0.361 | 0 | 563 |
| startup | 50000000 | native-O3 | 0.334 | 0 | 563 |
| startup | 50000000 | vm | 0.521 |  |  |
| startup | 100000000 | interp | 2.387 |  |  |
| startup | 100000000 | c | 0.343 |  |  |
| startup | 100000000 | native-O0 | 0.333 | 0 | 646 |
| startup | 100000000 | native-O1 | 0.343 | 0 | 563 |
| startup | 100000000 | native-O2 | 0.339 | 0 | 563 |
| startup | 100000000 | native-O3 | 0.340 | 0 | 563 |
