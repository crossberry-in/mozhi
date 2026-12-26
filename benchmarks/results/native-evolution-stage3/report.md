# Native evolution — stage3

Platform: `Linux-5.10.134-013.15.kangaroo.al8.x86_64-x86_64-with-glibc2.41`

Verification chain: interp == C at <=10M; at 50M/100M the verified C
output anchors native and VM. Rows show median wall time; spills are
backend-reported spill slots; Bin bytes is the emitted .s size.

| Workload | N | Engine | Median ms | Spills | Bin bytes |
| --- | ---: | --- | ---: | ---: | ---: |
| arithmetic | 0 | interp | 3.826 |  |  |
| arithmetic | 0 | c | 0.359 |  |  |
| arithmetic | 0 | python | 12.155 |  |  |
| arithmetic | 0 | native-O0 | 0.344 | 17 | 2239 |
| arithmetic | 0 | native-O1 | 0.341 | 13 | 1920 |
| arithmetic | 0 | native-O2 | 0.363 | 13 | 1920 |
| arithmetic | 0 | native-O3 | 0.416 | 13 | 1920 |
| arithmetic | 1000000 | interp | 105.241 |  |  |
| arithmetic | 1000000 | c | 1.300 |  |  |
| arithmetic | 1000000 | python | 126.412 |  |  |
| arithmetic | 1000000 | native-O0 | 8.121 | 17 | 2245 |
| arithmetic | 1000000 | native-O1 | 5.451 | 13 | 1926 |
| arithmetic | 1000000 | native-O2 | 7.488 | 13 | 1926 |
| arithmetic | 1000000 | native-O3 | 3.757 | 13 | 5391 |
| arithmetic | 1000000 | vm | 182.921 |  |  |
| arithmetic | 10000000 | interp | 1018.771 |  |  |
| arithmetic | 10000000 | c | 9.048 |  |  |
| arithmetic | 10000000 | python | 1122.067 |  |  |
| arithmetic | 10000000 | native-O0 | 76.727 | 17 | 2246 |
| arithmetic | 10000000 | native-O1 | 49.012 | 13 | 1927 |
| arithmetic | 10000000 | native-O2 | 48.962 | 13 | 1927 |
| arithmetic | 10000000 | native-O3 | 34.620 | 13 | 5392 |
| arithmetic | 10000000 | vm | 1840.357 |  |  |
| arithmetic | 50000000 | interp | 5143.843 |  |  |
| arithmetic | 50000000 | c | 43.771 |  |  |
| arithmetic | 50000000 | native-O0 | 380.743 | 17 | 2246 |
| arithmetic | 50000000 | native-O1 | 243.906 | 13 | 1927 |
| arithmetic | 50000000 | native-O2 | 247.020 | 13 | 1927 |
| arithmetic | 50000000 | native-O3 | 170.388 | 13 | 5392 |
| arithmetic | 50000000 | vm | 9171.266 |  |  |
| arithmetic | 100000000 | interp | 10309.595 |  |  |
| arithmetic | 100000000 | c | 86.283 |  |  |
| arithmetic | 100000000 | native-O0 | 759.810 | 17 | 2247 |
| arithmetic | 100000000 | native-O1 | 491.851 | 13 | 1928 |
| arithmetic | 100000000 | native-O2 | 484.173 | 13 | 1928 |
| arithmetic | 100000000 | native-O3 | 340.916 | 13 | 5393 |
| lcg | 0 | interp | 3.088 |  |  |
| lcg | 0 | c | 0.334 |  |  |
| lcg | 0 | python | 10.763 |  |  |
| lcg | 0 | native-O0 | 0.323 | 15 | 2127 |
| lcg | 0 | native-O1 | 0.696 | 12 | 1860 |
| lcg | 0 | native-O2 | 0.345 | 12 | 1860 |
| lcg | 0 | native-O3 | 0.314 | 12 | 1860 |
| lcg | 1000000 | interp | 89.039 |  |  |
| lcg | 1000000 | c | 1.503 |  |  |
| lcg | 1000000 | python | 191.690 |  |  |
| lcg | 1000000 | native-O0 | 17.012 | 15 | 2133 |
| lcg | 1000000 | native-O1 | 13.128 | 12 | 1866 |
| lcg | 1000000 | native-O2 | 13.162 | 12 | 1866 |
| lcg | 1000000 | native-O3 | 11.394 | 12 | 4992 |
| lcg | 1000000 | vm | 164.245 |  |  |
| lcg | 10000000 | interp | 878.381 |  |  |
| lcg | 10000000 | c | 11.556 |  |  |
| lcg | 10000000 | python | 1841.136 |  |  |
| lcg | 10000000 | native-O0 | 163.599 | 15 | 2134 |
| lcg | 10000000 | native-O1 | 127.815 | 12 | 1867 |
| lcg | 10000000 | native-O2 | 127.512 | 12 | 1867 |
| lcg | 10000000 | native-O3 | 107.217 | 12 | 4993 |
| lcg | 10000000 | vm | 1659.283 |  |  |
| lcg | 50000000 | interp | 4410.972 |  |  |
| lcg | 50000000 | c | 56.438 |  |  |
| lcg | 50000000 | native-O0 | 815.179 | 15 | 2134 |
| lcg | 50000000 | native-O1 | 636.944 | 12 | 1867 |
| lcg | 50000000 | native-O2 | 642.246 | 12 | 1867 |
| lcg | 50000000 | native-O3 | 545.800 | 12 | 4993 |
| lcg | 50000000 | vm | 8287.277 |  |  |
| lcg | 100000000 | interp | 8734.215 |  |  |
| lcg | 100000000 | c | 112.611 |  |  |
| lcg | 100000000 | native-O0 | 1649.206 | 15 | 2135 |
| lcg | 100000000 | native-O1 | 1290.136 | 12 | 1868 |
| lcg | 100000000 | native-O2 | 1270.983 | 12 | 1868 |
| lcg | 100000000 | native-O3 | 1084.506 | 12 | 4994 |
| fibonacci | 0 | interp | 24.972 |  |  |
| fibonacci | 0 | c | 0.426 |  |  |
| fibonacci | 0 | python | 18.345 |  |  |
| fibonacci | 0 | native-O0 | 0.897 | 10 | 2111 |
| fibonacci | 0 | native-O1 | 0.807 | 7 | 1816 |
| fibonacci | 0 | native-O2 | 0.917 | 7 | 1816 |
| fibonacci | 0 | native-O3 | 0.820 | 7 | 1816 |
| fibonacci | 1000000 | interp | 25.670 |  |  |
| fibonacci | 1000000 | c | 0.427 |  |  |
| fibonacci | 1000000 | python | 18.239 |  |  |
| fibonacci | 1000000 | native-O0 | 0.846 | 10 | 2111 |
| fibonacci | 1000000 | native-O1 | 0.767 | 7 | 1816 |
| fibonacci | 1000000 | native-O2 | 0.791 | 7 | 1816 |
| fibonacci | 1000000 | native-O3 | 0.777 | 7 | 1816 |
| fibonacci | 1000000 | vm | 80.938 |  |  |
| fibonacci | 10000000 | interp | 23.439 |  |  |
| fibonacci | 10000000 | c | 0.430 |  |  |
| fibonacci | 10000000 | python | 18.790 |  |  |
| fibonacci | 10000000 | native-O0 | 0.828 | 10 | 2111 |
| fibonacci | 10000000 | native-O1 | 0.789 | 7 | 1816 |
| fibonacci | 10000000 | native-O2 | 0.771 | 7 | 1816 |
| fibonacci | 10000000 | native-O3 | 0.774 | 7 | 1816 |
| fibonacci | 10000000 | vm | 80.841 |  |  |
| fibonacci | 50000000 | interp | 23.573 |  |  |
| fibonacci | 50000000 | c | 0.468 |  |  |
| fibonacci | 50000000 | native-O0 | 0.879 | 10 | 2111 |
| fibonacci | 50000000 | native-O1 | 0.787 | 7 | 1816 |
| fibonacci | 50000000 | native-O2 | 0.792 | 7 | 1816 |
| fibonacci | 50000000 | native-O3 | 0.789 | 7 | 1816 |
| fibonacci | 50000000 | vm | 80.737 |  |  |
| fibonacci | 100000000 | interp | 23.430 |  |  |
| fibonacci | 100000000 | c | 0.424 |  |  |
| fibonacci | 100000000 | native-O0 | 0.830 | 10 | 2111 |
| fibonacci | 100000000 | native-O1 | 0.792 | 7 | 1816 |
| fibonacci | 100000000 | native-O2 | 0.769 | 7 | 1816 |
| fibonacci | 100000000 | native-O3 | 0.841 | 7 | 1816 |
| calls | 0 | interp | 2.524 |  |  |
| calls | 0 | c | 0.328 |  |  |
| calls | 0 | python | 11.067 |  |  |
| calls | 0 | native-O0 | 0.318 | 25 | 3208 |
| calls | 0 | native-O1 | 0.328 | 16 | 2621 |
| calls | 0 | native-O2 | 0.317 | 16 | 2621 |
| calls | 0 | native-O3 | 0.349 | 16 | 2621 |
| calls | 1000000 | interp | 257.622 |  |  |
| calls | 1000000 | c | 1.633 |  |  |
| calls | 1000000 | python | 233.808 |  |  |
| calls | 1000000 | native-O0 | 9.317 | 25 | 3214 |
| calls | 1000000 | native-O1 | 6.746 | 16 | 2627 |
| calls | 1000000 | native-O2 | 6.530 | 16 | 2627 |
| calls | 1000000 | native-O3 | 6.051 | 16 | 5203 |
| calls | 1000000 | vm | 806.805 |  |  |
| calls | 10000000 | interp | 2577.617 |  |  |
| calls | 10000000 | c | 15.974 |  |  |
| calls | 10000000 | python | 2229.211 |  |  |
| calls | 10000000 | native-O0 | 88.537 | 25 | 3215 |
| calls | 10000000 | native-O1 | 63.070 | 16 | 2628 |
| calls | 10000000 | native-O2 | 62.714 | 16 | 2628 |
| calls | 10000000 | native-O3 | 57.081 | 16 | 5204 |
| calls | 10000000 | vm | 7844.667 |  |  |
| calls | 50000000 | interp | 13029.642 |  |  |
| calls | 50000000 | c | 76.029 |  |  |
| calls | 50000000 | native-O0 | 452.446 | 25 | 3215 |
| calls | 50000000 | native-O1 | 312.286 | 16 | 2628 |
| calls | 50000000 | native-O2 | 313.776 | 16 | 2628 |
| calls | 50000000 | native-O3 | 282.310 | 16 | 5204 |
| calls | 50000000 | vm | 39204.923 |  |  |
| calls | 100000000 | c | 154.197 |  |  |
| calls | 100000000 | native-O0 | 906.099 | 25 | 3216 |
| calls | 100000000 | native-O1 | 616.709 | 16 | 2629 |
| calls | 100000000 | native-O2 | 620.262 | 16 | 2629 |
| calls | 100000000 | native-O3 | 562.285 | 16 | 5205 |
| startup | 0 | interp | 3.370 |  |  |
| startup | 0 | c | 0.313 |  |  |
| startup | 0 | python | 11.127 |  |  |
| startup | 0 | native-O0 | 0.322 | 0 | 639 |
| startup | 0 | native-O1 | 0.313 | 0 | 628 |
| startup | 0 | native-O2 | 0.315 | 0 | 628 |
| startup | 0 | native-O3 | 0.315 | 0 | 628 |
| startup | 1000000 | interp | 2.417 |  |  |
| startup | 1000000 | c | 0.309 |  |  |
| startup | 1000000 | python | 11.147 |  |  |
| startup | 1000000 | native-O0 | 0.320 | 0 | 639 |
| startup | 1000000 | native-O1 | 0.309 | 0 | 628 |
| startup | 1000000 | native-O2 | 0.347 | 0 | 628 |
| startup | 1000000 | native-O3 | 0.319 | 0 | 628 |
| startup | 1000000 | vm | 0.553 |  |  |
| startup | 10000000 | interp | 2.492 |  |  |
| startup | 10000000 | c | 0.349 |  |  |
| startup | 10000000 | python | 11.120 |  |  |
| startup | 10000000 | native-O0 | 0.345 | 0 | 639 |
| startup | 10000000 | native-O1 | 0.314 | 0 | 628 |
| startup | 10000000 | native-O2 | 0.317 | 0 | 628 |
| startup | 10000000 | native-O3 | 0.345 | 0 | 628 |
| startup | 10000000 | vm | 0.536 |  |  |
| startup | 50000000 | interp | 2.497 |  |  |
| startup | 50000000 | c | 0.337 |  |  |
| startup | 50000000 | native-O0 | 0.336 | 0 | 639 |
| startup | 50000000 | native-O1 | 0.367 | 0 | 628 |
| startup | 50000000 | native-O2 | 0.611 | 0 | 628 |
| startup | 50000000 | native-O3 | 0.366 | 0 | 628 |
| startup | 50000000 | vm | 0.555 |  |  |
| startup | 100000000 | interp | 2.568 |  |  |
| startup | 100000000 | c | 0.344 |  |  |
| startup | 100000000 | native-O0 | 1.009 | 0 | 639 |
| startup | 100000000 | native-O1 | 0.333 | 0 | 628 |
| startup | 100000000 | native-O2 | 0.332 | 0 | 628 |
| startup | 100000000 | native-O3 | 0.337 | 0 | 628 |
