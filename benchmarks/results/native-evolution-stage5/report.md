# Native evolution — stage5

Platform: `Linux-5.10.134-013.15.kangaroo.al8.x86_64-x86_64-with-glibc2.41`

Verification chain: interp == C at <=10M; at 50M/100M the verified C
output anchors native and VM. Rows show median wall time; spills are
backend-reported spill slots; Bin bytes is the emitted .s size.

| Workload | N | Engine | Median ms | Spills | Bin bytes |
| --- | ---: | --- | ---: | ---: | ---: |
| arithmetic | 0 | interp | 2.615 |  |  |
| arithmetic | 0 | c | 0.325 |  |  |
| arithmetic | 0 | python | 11.036 |  |  |
| arithmetic | 0 | native-O0 | 0.321 | 16 | 2159 |
| arithmetic | 0 | native-O1 | 0.317 | 11 | 1855 |
| arithmetic | 0 | native-O2 | 0.329 | 11 | 1855 |
| arithmetic | 0 | native-O3 | 0.309 | 10 | 1804 |
| arithmetic | 1000000 | interp | 103.501 |  |  |
| arithmetic | 1000000 | c | 1.227 |  |  |
| arithmetic | 1000000 | python | 122.332 |  |  |
| arithmetic | 1000000 | native-O0 | 6.589 | 16 | 2165 |
| arithmetic | 1000000 | native-O1 | 3.791 | 11 | 1861 |
| arithmetic | 1000000 | native-O2 | 3.854 | 11 | 1861 |
| arithmetic | 1000000 | native-O3 | 3.202 | 12 | 3632 |
| arithmetic | 1000000 | vm | 182.648 |  |  |
| arithmetic | 10000000 | interp | 1022.902 |  |  |
| arithmetic | 10000000 | c | 9.900 |  |  |
| arithmetic | 10000000 | python | 1148.131 |  |  |
| arithmetic | 10000000 | native-O0 | 62.581 | 16 | 2166 |
| arithmetic | 10000000 | native-O1 | 34.805 | 11 | 1862 |
| arithmetic | 10000000 | native-O2 | 34.834 | 11 | 1862 |
| arithmetic | 10000000 | native-O3 | 28.409 | 12 | 3633 |
| arithmetic | 10000000 | vm | 1815.492 |  |  |
| arithmetic | 50000000 | interp | 5160.747 |  |  |
| arithmetic | 50000000 | c | 45.628 |  |  |
| arithmetic | 50000000 | native-O0 | 310.907 | 16 | 2166 |
| arithmetic | 50000000 | native-O1 | 171.822 | 11 | 1862 |
| arithmetic | 50000000 | native-O2 | 172.311 | 11 | 1862 |
| arithmetic | 50000000 | native-O3 | 141.898 | 12 | 3633 |
| arithmetic | 50000000 | vm | 9178.671 |  |  |
| arithmetic | 100000000 | interp | 10221.038 |  |  |
| arithmetic | 100000000 | c | 86.324 |  |  |
| arithmetic | 100000000 | native-O0 | 621.172 | 16 | 2167 |
| arithmetic | 100000000 | native-O1 | 343.893 | 11 | 1863 |
| arithmetic | 100000000 | native-O2 | 354.006 | 11 | 1863 |
| arithmetic | 100000000 | native-O3 | 284.845 | 12 | 3634 |
| lcg | 0 | interp | 3.540 |  |  |
| lcg | 0 | c | 0.359 |  |  |
| lcg | 0 | python | 11.866 |  |  |
| lcg | 0 | native-O0 | 0.331 | 14 | 2047 |
| lcg | 0 | native-O1 | 0.377 | 10 | 1797 |
| lcg | 0 | native-O2 | 0.325 | 10 | 1797 |
| lcg | 0 | native-O3 | 0.321 | 9 | 1746 |
| lcg | 1000000 | interp | 104.756 |  |  |
| lcg | 1000000 | c | 1.469 |  |  |
| lcg | 1000000 | python | 192.694 |  |  |
| lcg | 1000000 | native-O0 | 15.426 | 14 | 2053 |
| lcg | 1000000 | native-O1 | 11.457 | 10 | 1803 |
| lcg | 1000000 | native-O2 | 11.413 | 10 | 1803 |
| lcg | 1000000 | native-O3 | 7.221 | 11 | 3295 |
| lcg | 1000000 | vm | 164.093 |  |  |
| lcg | 10000000 | interp | 895.616 |  |  |
| lcg | 10000000 | c | 11.750 |  |  |
| lcg | 10000000 | python | 1820.166 |  |  |
| lcg | 10000000 | native-O0 | 149.155 | 14 | 2054 |
| lcg | 10000000 | native-O1 | 110.226 | 10 | 1804 |
| lcg | 10000000 | native-O2 | 110.370 | 10 | 1804 |
| lcg | 10000000 | native-O3 | 68.581 | 11 | 3296 |
| lcg | 10000000 | vm | 1654.456 |  |  |
| lcg | 50000000 | interp | 4344.151 |  |  |
| lcg | 50000000 | c | 56.507 |  |  |
| lcg | 50000000 | native-O0 | 743.940 | 14 | 2054 |
| lcg | 50000000 | native-O1 | 550.801 | 10 | 1804 |
| lcg | 50000000 | native-O2 | 552.519 | 10 | 1804 |
| lcg | 50000000 | native-O3 | 343.076 | 11 | 3296 |
| lcg | 50000000 | vm | 8281.106 |  |  |
| lcg | 100000000 | interp | 8654.778 |  |  |
| lcg | 100000000 | c | 112.556 |  |  |
| lcg | 100000000 | native-O0 | 1512.662 | 14 | 2055 |
| lcg | 100000000 | native-O1 | 1114.654 | 10 | 1805 |
| lcg | 100000000 | native-O2 | 1099.724 | 10 | 1805 |
| lcg | 100000000 | native-O3 | 687.319 | 11 | 3297 |
| fibonacci | 0 | interp | 24.697 |  |  |
| fibonacci | 0 | c | 0.426 |  |  |
| fibonacci | 0 | python | 18.666 |  |  |
| fibonacci | 0 | native-O0 | 0.835 | 8 | 2058 |
| fibonacci | 0 | native-O1 | 0.779 | 6 | 1772 |
| fibonacci | 0 | native-O2 | 0.759 | 6 | 1772 |
| fibonacci | 0 | native-O3 | 0.763 | 6 | 1772 |
| fibonacci | 1000000 | interp | 23.120 |  |  |
| fibonacci | 1000000 | c | 0.424 |  |  |
| fibonacci | 1000000 | python | 18.646 |  |  |
| fibonacci | 1000000 | native-O0 | 0.831 | 8 | 2058 |
| fibonacci | 1000000 | native-O1 | 0.763 | 6 | 1772 |
| fibonacci | 1000000 | native-O2 | 0.777 | 6 | 1772 |
| fibonacci | 1000000 | native-O3 | 0.766 | 6 | 1772 |
| fibonacci | 1000000 | vm | 81.925 |  |  |
| fibonacci | 10000000 | interp | 24.329 |  |  |
| fibonacci | 10000000 | c | 0.451 |  |  |
| fibonacci | 10000000 | python | 19.072 |  |  |
| fibonacci | 10000000 | native-O0 | 0.897 | 8 | 2058 |
| fibonacci | 10000000 | native-O1 | 0.802 | 6 | 1772 |
| fibonacci | 10000000 | native-O2 | 0.765 | 6 | 1772 |
| fibonacci | 10000000 | native-O3 | 0.770 | 6 | 1772 |
| fibonacci | 10000000 | vm | 81.487 |  |  |
| fibonacci | 50000000 | interp | 24.300 |  |  |
| fibonacci | 50000000 | c | 0.435 |  |  |
| fibonacci | 50000000 | native-O0 | 0.877 | 8 | 2058 |
| fibonacci | 50000000 | native-O1 | 0.879 | 6 | 1772 |
| fibonacci | 50000000 | native-O2 | 0.937 | 6 | 1772 |
| fibonacci | 50000000 | native-O3 | 0.778 | 6 | 1772 |
| fibonacci | 50000000 | vm | 81.471 |  |  |
| fibonacci | 100000000 | interp | 27.065 |  |  |
| fibonacci | 100000000 | c | 0.457 |  |  |
| fibonacci | 100000000 | native-O0 | 0.924 | 8 | 2058 |
| fibonacci | 100000000 | native-O1 | 0.770 | 6 | 1772 |
| fibonacci | 100000000 | native-O2 | 0.774 | 6 | 1772 |
| fibonacci | 100000000 | native-O3 | 0.783 | 6 | 1772 |
| calls | 0 | interp | 2.753 |  |  |
| calls | 0 | c | 0.343 |  |  |
| calls | 0 | python | 12.013 |  |  |
| calls | 0 | native-O0 | 0.354 | 23 | 3122 |
| calls | 0 | native-O1 | 0.402 | 13 | 2511 |
| calls | 0 | native-O2 | 0.392 | 13 | 2511 |
| calls | 0 | native-O3 | 0.347 | 12 | 2460 |
| calls | 1000000 | interp | 272.383 |  |  |
| calls | 1000000 | c | 1.855 |  |  |
| calls | 1000000 | python | 232.425 |  |  |
| calls | 1000000 | native-O0 | 9.640 | 23 | 3128 |
| calls | 1000000 | native-O1 | 6.116 | 13 | 2517 |
| calls | 1000000 | native-O2 | 6.111 | 13 | 2517 |
| calls | 1000000 | native-O3 | 6.039 | 14 | 3823 |
| calls | 1000000 | vm | 785.203 |  |  |
| calls | 10000000 | interp | 2652.606 |  |  |
| calls | 10000000 | c | 15.861 |  |  |
| calls | 10000000 | python | 2250.583 |  |  |
| calls | 10000000 | native-O0 | 91.135 | 23 | 3129 |
| calls | 10000000 | native-O1 | 57.548 | 13 | 2518 |
| calls | 10000000 | native-O2 | 57.429 | 13 | 2518 |
| calls | 10000000 | native-O3 | 56.472 | 14 | 3824 |
| calls | 10000000 | vm | 7834.222 |  |  |
| calls | 50000000 | interp | 13035.595 |  |  |
| calls | 50000000 | c | 76.795 |  |  |
| calls | 50000000 | native-O0 | 452.977 | 23 | 3129 |
| calls | 50000000 | native-O1 | 287.106 | 13 | 2518 |
| calls | 50000000 | native-O2 | 289.569 | 13 | 2518 |
| calls | 50000000 | native-O3 | 282.160 | 14 | 3824 |
| calls | 50000000 | vm | 39358.611 |  |  |
| calls | 100000000 | c | 159.987 |  |  |
| calls | 100000000 | native-O0 | 904.051 | 23 | 3130 |
| calls | 100000000 | native-O1 | 576.466 | 13 | 2519 |
| calls | 100000000 | native-O2 | 577.604 | 13 | 2519 |
| calls | 100000000 | native-O3 | 560.487 | 14 | 3825 |
| startup | 0 | interp | 3.163 |  |  |
| startup | 0 | c | 0.315 |  |  |
| startup | 0 | python | 10.703 |  |  |
| startup | 0 | native-O0 | 0.305 | 0 | 646 |
| startup | 0 | native-O1 | 0.306 | 0 | 563 |
| startup | 0 | native-O2 | 0.308 | 0 | 563 |
| startup | 0 | native-O3 | 0.313 | 0 | 563 |
| startup | 1000000 | interp | 2.410 |  |  |
| startup | 1000000 | c | 0.325 |  |  |
| startup | 1000000 | python | 10.624 |  |  |
| startup | 1000000 | native-O0 | 0.303 | 0 | 646 |
| startup | 1000000 | native-O1 | 0.340 | 0 | 563 |
| startup | 1000000 | native-O2 | 0.313 | 0 | 563 |
| startup | 1000000 | native-O3 | 0.297 | 0 | 563 |
| startup | 1000000 | vm | 0.517 |  |  |
| startup | 10000000 | interp | 2.432 |  |  |
| startup | 10000000 | c | 0.311 |  |  |
| startup | 10000000 | python | 11.158 |  |  |
| startup | 10000000 | native-O0 | 0.307 | 0 | 646 |
| startup | 10000000 | native-O1 | 0.313 | 0 | 563 |
| startup | 10000000 | native-O2 | 0.306 | 0 | 563 |
| startup | 10000000 | native-O3 | 0.319 | 0 | 563 |
| startup | 10000000 | vm | 0.509 |  |  |
| startup | 50000000 | interp | 2.300 |  |  |
| startup | 50000000 | c | 0.321 |  |  |
| startup | 50000000 | native-O0 | 0.330 | 0 | 646 |
| startup | 50000000 | native-O1 | 0.320 | 0 | 563 |
| startup | 50000000 | native-O2 | 0.364 | 0 | 563 |
| startup | 50000000 | native-O3 | 0.353 | 0 | 563 |
| startup | 50000000 | vm | 0.562 |  |  |
| startup | 100000000 | interp | 2.400 |  |  |
| startup | 100000000 | c | 0.341 |  |  |
| startup | 100000000 | native-O0 | 0.326 | 0 | 646 |
| startup | 100000000 | native-O1 | 0.334 | 0 | 563 |
| startup | 100000000 | native-O2 | 0.318 | 0 | 563 |
| startup | 100000000 | native-O3 | 0.327 | 0 | 563 |
