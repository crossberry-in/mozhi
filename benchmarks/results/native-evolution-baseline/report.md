# Native evolution — baseline

Platform: `Linux-5.10.134-013.15.kangaroo.al8.x86_64-x86_64-with-glibc2.41`

Verification chain: interp == C at <=10M; at 50M/100M the verified C
output anchors native and VM. Rows show median wall time; spills are
backend-reported spill slots; Bin bytes is the emitted .s size.

| Workload | N | Engine | Median ms | Spills | Bin bytes |
| --- | ---: | --- | ---: | ---: | ---: |
| arithmetic | 0 | interp | 2.991 |  |  |
| arithmetic | 0 | c | 0.342 |  |  |
| arithmetic | 0 | python | 11.987 |  |  |
| arithmetic | 0 | native-O0 | 0.348 | 17 | 2239 |
| arithmetic | 0 | native-O1 | 0.332 | 19 | 2252 |
| arithmetic | 0 | native-O2 | 0.330 | 19 | 2252 |
| arithmetic | 0 | native-O3 | 0.349 | 19 | 2252 |
| arithmetic | 1000000 | interp | 105.471 |  |  |
| arithmetic | 1000000 | c | 1.231 |  |  |
| arithmetic | 1000000 | python | 124.167 |  |  |
| arithmetic | 1000000 | native-O0 | 8.176 | 17 | 2245 |
| arithmetic | 1000000 | native-O1 | 8.131 | 19 | 2258 |
| arithmetic | 1000000 | native-O2 | 8.157 | 19 | 2258 |
| arithmetic | 1000000 | native-O3 | 8.109 | 19 | 2258 |
| arithmetic | 1000000 | vm | 183.022 |  |  |
| arithmetic | 10000000 | interp | 1026.471 |  |  |
| arithmetic | 10000000 | c | 9.102 |  |  |
| arithmetic | 10000000 | python | 1111.692 |  |  |
| arithmetic | 10000000 | native-O0 | 76.769 | 17 | 2246 |
| arithmetic | 10000000 | native-O1 | 77.289 | 19 | 2259 |
| arithmetic | 10000000 | native-O2 | 77.124 | 19 | 2259 |
| arithmetic | 10000000 | native-O3 | 76.504 | 19 | 2259 |
| arithmetic | 10000000 | vm | 1825.997 |  |  |
| arithmetic | 50000000 | interp | 5180.719 |  |  |
| arithmetic | 50000000 | c | 53.829 |  |  |
| arithmetic | 50000000 | native-O0 | 390.185 | 17 | 2246 |
| arithmetic | 50000000 | native-O1 | 380.728 | 19 | 2259 |
| arithmetic | 50000000 | native-O2 | 380.733 | 19 | 2259 |
| arithmetic | 50000000 | native-O3 | 381.558 | 19 | 2259 |
| arithmetic | 50000000 | vm | 9186.019 |  |  |
| arithmetic | 100000000 | interp | 10146.226 |  |  |
| arithmetic | 100000000 | c | 86.591 |  |  |
| arithmetic | 100000000 | native-O0 | 759.979 | 17 | 2247 |
| arithmetic | 100000000 | native-O1 | 758.933 | 19 | 2260 |
| arithmetic | 100000000 | native-O2 | 777.451 | 19 | 2260 |
| arithmetic | 100000000 | native-O3 | 769.704 | 19 | 2260 |
| lcg | 0 | interp | 3.786 |  |  |
| lcg | 0 | c | 0.334 |  |  |
| lcg | 0 | python | 10.867 |  |  |
| lcg | 0 | native-O0 | 0.330 | 15 | 2127 |
| lcg | 0 | native-O1 | 0.329 | 17 | 2140 |
| lcg | 0 | native-O2 | 0.330 | 17 | 2140 |
| lcg | 0 | native-O3 | 0.338 | 17 | 2140 |
| lcg | 1000000 | interp | 90.881 |  |  |
| lcg | 1000000 | c | 1.504 |  |  |
| lcg | 1000000 | python | 194.449 |  |  |
| lcg | 1000000 | native-O0 | 16.877 | 15 | 2133 |
| lcg | 1000000 | native-O1 | 16.851 | 17 | 2146 |
| lcg | 1000000 | native-O2 | 16.918 | 17 | 2146 |
| lcg | 1000000 | native-O3 | 16.859 | 17 | 2146 |
| lcg | 1000000 | vm | 165.781 |  |  |
| lcg | 10000000 | interp | 883.781 |  |  |
| lcg | 10000000 | c | 11.735 |  |  |
| lcg | 10000000 | python | 1829.498 |  |  |
| lcg | 10000000 | native-O0 | 164.175 | 15 | 2134 |
| lcg | 10000000 | native-O1 | 163.846 | 17 | 2147 |
| lcg | 10000000 | native-O2 | 164.631 | 17 | 2147 |
| lcg | 10000000 | native-O3 | 164.427 | 17 | 2147 |
| lcg | 10000000 | vm | 1664.604 |  |  |
| lcg | 50000000 | interp | 4275.044 |  |  |
| lcg | 50000000 | c | 56.502 |  |  |
| lcg | 50000000 | native-O0 | 817.390 | 15 | 2134 |
| lcg | 50000000 | native-O1 | 828.000 | 17 | 2147 |
| lcg | 50000000 | native-O2 | 815.806 | 17 | 2147 |
| lcg | 50000000 | native-O3 | 816.144 | 17 | 2147 |
| lcg | 50000000 | vm | 8273.222 |  |  |
| lcg | 100000000 | interp | 8698.479 |  |  |
| lcg | 100000000 | c | 112.725 |  |  |
| lcg | 100000000 | native-O0 | 1644.859 | 15 | 2135 |
| lcg | 100000000 | native-O1 | 1649.932 | 17 | 2148 |
| lcg | 100000000 | native-O2 | 1631.070 | 17 | 2148 |
| lcg | 100000000 | native-O3 | 1644.272 | 17 | 2148 |
| fibonacci | 0 | interp | 24.679 |  |  |
| fibonacci | 0 | c | 0.422 |  |  |
| fibonacci | 0 | python | 18.553 |  |  |
| fibonacci | 0 | native-O0 | 0.828 | 10 | 2111 |
| fibonacci | 0 | native-O1 | 1.046 | 13 | 2177 |
| fibonacci | 0 | native-O2 | 1.019 | 13 | 2177 |
| fibonacci | 0 | native-O3 | 1.029 | 13 | 2177 |
| fibonacci | 1000000 | interp | 23.447 |  |  |
| fibonacci | 1000000 | c | 0.476 |  |  |
| fibonacci | 1000000 | python | 18.418 |  |  |
| fibonacci | 1000000 | native-O0 | 0.841 | 10 | 2111 |
| fibonacci | 1000000 | native-O1 | 0.992 | 13 | 2177 |
| fibonacci | 1000000 | native-O2 | 0.994 | 13 | 2177 |
| fibonacci | 1000000 | native-O3 | 0.986 | 13 | 2177 |
| fibonacci | 1000000 | vm | 81.787 |  |  |
| fibonacci | 10000000 | interp | 24.021 |  |  |
| fibonacci | 10000000 | c | 0.421 |  |  |
| fibonacci | 10000000 | python | 18.906 |  |  |
| fibonacci | 10000000 | native-O0 | 0.842 | 10 | 2111 |
| fibonacci | 10000000 | native-O1 | 1.040 | 13 | 2177 |
| fibonacci | 10000000 | native-O2 | 1.027 | 13 | 2177 |
| fibonacci | 10000000 | native-O3 | 0.977 | 13 | 2177 |
| fibonacci | 10000000 | vm | 80.960 |  |  |
| fibonacci | 50000000 | interp | 23.786 |  |  |
| fibonacci | 50000000 | c | 0.431 |  |  |
| fibonacci | 50000000 | native-O0 | 0.835 | 10 | 2111 |
| fibonacci | 50000000 | native-O1 | 0.995 | 13 | 2177 |
| fibonacci | 50000000 | native-O2 | 0.998 | 13 | 2177 |
| fibonacci | 50000000 | native-O3 | 1.007 | 13 | 2177 |
| fibonacci | 50000000 | vm | 81.171 |  |  |
| fibonacci | 100000000 | interp | 23.479 |  |  |
| fibonacci | 100000000 | c | 0.423 |  |  |
| fibonacci | 100000000 | native-O0 | 0.824 | 10 | 2111 |
| fibonacci | 100000000 | native-O1 | 0.995 | 13 | 2177 |
| fibonacci | 100000000 | native-O2 | 0.992 | 13 | 2177 |
| fibonacci | 100000000 | native-O3 | 0.997 | 13 | 2177 |
| calls | 0 | interp | 2.454 |  |  |
| calls | 0 | c | 0.326 |  |  |
| calls | 0 | python | 11.134 |  |  |
| calls | 0 | native-O0 | 0.333 | 25 | 3208 |
| calls | 0 | native-O1 | 0.341 | 27 | 3221 |
| calls | 0 | native-O2 | 0.332 | 27 | 3221 |
| calls | 0 | native-O3 | 0.321 | 27 | 3221 |
| calls | 1000000 | interp | 262.719 |  |  |
| calls | 1000000 | c | 1.808 |  |  |
| calls | 1000000 | python | 234.990 |  |  |
| calls | 1000000 | native-O0 | 9.124 | 25 | 3214 |
| calls | 1000000 | native-O1 | 9.221 | 27 | 3227 |
| calls | 1000000 | native-O2 | 9.301 | 27 | 3227 |
| calls | 1000000 | native-O3 | 9.221 | 27 | 3227 |
| calls | 1000000 | vm | 790.278 |  |  |
| calls | 10000000 | interp | 2600.831 |  |  |
| calls | 10000000 | c | 16.013 |  |  |
| calls | 10000000 | python | 2194.057 |  |  |
| calls | 10000000 | native-O0 | 87.960 | 25 | 3215 |
| calls | 10000000 | native-O1 | 88.815 | 27 | 3228 |
| calls | 10000000 | native-O2 | 89.671 | 27 | 3228 |
| calls | 10000000 | native-O3 | 89.736 | 27 | 3228 |
| calls | 10000000 | vm | 7837.711 |  |  |
| calls | 50000000 | interp | 13049.442 |  |  |
| calls | 50000000 | c | 78.074 |  |  |
| calls | 50000000 | native-O0 | 456.851 | 25 | 3215 |
| calls | 50000000 | native-O1 | 447.103 | 27 | 3228 |
| calls | 50000000 | native-O2 | 448.024 | 27 | 3228 |
| calls | 50000000 | native-O3 | 445.264 | 27 | 3228 |
| calls | 50000000 | vm | 39149.762 |  |  |
| calls | 100000000 | c | 154.399 |  |  |
| calls | 100000000 | native-O0 | 890.339 | 25 | 3216 |
| calls | 100000000 | native-O1 | 893.423 | 27 | 3229 |
| calls | 100000000 | native-O2 | 889.783 | 27 | 3229 |
| calls | 100000000 | native-O3 | 905.274 | 27 | 3229 |
| startup | 0 | interp | 3.699 |  |  |
| startup | 0 | c | 0.363 |  |  |
| startup | 0 | python | 12.289 |  |  |
| startup | 0 | native-O0 | 0.378 | 0 | 639 |
| startup | 0 | native-O1 | 0.344 | 0 | 628 |
| startup | 0 | native-O2 | 0.323 | 0 | 628 |
| startup | 0 | native-O3 | 0.330 | 0 | 628 |
| startup | 1000000 | interp | 2.854 |  |  |
| startup | 1000000 | c | 0.318 |  |  |
| startup | 1000000 | python | 11.553 |  |  |
| startup | 1000000 | native-O0 | 0.381 | 0 | 639 |
| startup | 1000000 | native-O1 | 0.318 | 0 | 628 |
| startup | 1000000 | native-O2 | 0.324 | 0 | 628 |
| startup | 1000000 | native-O3 | 0.332 | 0 | 628 |
| startup | 1000000 | vm | 0.547 |  |  |
| startup | 10000000 | interp | 2.486 |  |  |
| startup | 10000000 | c | 0.326 |  |  |
| startup | 10000000 | python | 11.095 |  |  |
| startup | 10000000 | native-O0 | 0.340 | 0 | 639 |
| startup | 10000000 | native-O1 | 0.321 | 0 | 628 |
| startup | 10000000 | native-O2 | 0.319 | 0 | 628 |
| startup | 10000000 | native-O3 | 0.334 | 0 | 628 |
| startup | 10000000 | vm | 0.552 |  |  |
| startup | 50000000 | interp | 2.760 |  |  |
| startup | 50000000 | c | 0.349 |  |  |
| startup | 50000000 | native-O0 | 0.345 | 0 | 639 |
| startup | 50000000 | native-O1 | 0.342 | 0 | 628 |
| startup | 50000000 | native-O2 | 0.348 | 0 | 628 |
| startup | 50000000 | native-O3 | 0.341 | 0 | 628 |
| startup | 50000000 | vm | 0.519 |  |  |
| startup | 100000000 | interp | 2.526 |  |  |
| startup | 100000000 | c | 0.338 |  |  |
| startup | 100000000 | native-O0 | 0.412 | 0 | 639 |
| startup | 100000000 | native-O1 | 0.348 | 0 | 628 |
| startup | 100000000 | native-O2 | 0.375 | 0 | 628 |
| startup | 100000000 | native-O3 | 0.365 | 0 | 628 |
