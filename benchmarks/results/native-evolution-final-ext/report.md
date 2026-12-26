# Native evolution — final-ext

Platform: `Linux-5.10.134-013.16.2.kangaroo.al8.x86_64-x86_64-with-glibc2.41`

Verification chain: interp == C at <=10M; at 50M/100M the verified C
output anchors native and VM. Rows show median wall time; spills are
backend-reported spill slots; Bin bytes is the emitted .s size.

| Workload | N | Engine | Median ms | Spills | Bin bytes | RSS KB | CPU % |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| arithmetic | 0 | interp | 2.907 |  |  | 3708 | 91.2 |
| arithmetic | 0 | c | 0.390 |  |  | 4 | 36.0 |
| arithmetic | 0 | python | 11.322 |  |  | 10600 | 96.1 |
| arithmetic | 0 | native-O0 | 0.336 | 16 | 2159 | 4 | 35.0 |
| arithmetic | 0 | native-O1 | 0.330 | 11 | 1855 | 4 | 36.2 |
| arithmetic | 0 | native-O2 | 0.341 | 11 | 1855 | 4 | 33.6 |
| arithmetic | 0 | native-O3 | 0.339 | 10 | 1804 | 4 | 36.1 |
| arithmetic | 1000000 | interp | 103.347 |  |  | 6792 | 99.6 |
| arithmetic | 1000000 | c | 1.227 |  |  | 976 | 73.0 |
| arithmetic | 1000000 | python | 120.635 |  |  | 10132 | 99.4 |
| arithmetic | 1000000 | native-O0 | 6.706 | 16 | 2165 | 1088 | 91.2 |
| arithmetic | 1000000 | native-O1 | 3.916 | 11 | 1861 | 1132 | 95.8 |
| arithmetic | 1000000 | native-O2 | 3.979 | 11 | 1861 | 1080 | 88.1 |
| arithmetic | 1000000 | native-O3 | 3.227 | 13 | 3685 | 1100 | 96.3 |
| arithmetic | 1000000 | vm | 184.372 |  |  | 1384 | 99.9 |
| arithmetic | 10000000 | interp | 1013.492 |  |  | 4200 | 99.9 |
| arithmetic | 10000000 | c | 9.117 |  |  | 1104 | 95.1 |
| arithmetic | 10000000 | python | 1130.144 |  |  | 10232 | 99.9 |
| arithmetic | 10000000 | native-O0 | 62.873 | 16 | 2166 | 1092 | 99.2 |
| arithmetic | 10000000 | native-O1 | 35.416 | 11 | 1862 | 1080 | 99.1 |
| arithmetic | 10000000 | native-O2 | 34.896 | 11 | 1862 | 1132 | 98.1 |
| arithmetic | 10000000 | native-O3 | 28.565 | 13 | 3687 | 1044 | 98.5 |
| arithmetic | 10000000 | vm | 1819.398 |  |  | 1464 | 99.9 |
| arithmetic | 50000000 | interp | 5064.877 |  |  | 4252 | 100.0 |
| arithmetic | 50000000 | c | 43.667 |  |  | 1092 | 99.6 |
| arithmetic | 50000000 | native-O0 | 312.507 | 16 | 2166 | 1128 | 99.9 |
| arithmetic | 50000000 | native-O1 | 173.547 | 11 | 1862 | 1092 | 99.8 |
| arithmetic | 50000000 | native-O2 | 172.328 | 11 | 1862 | 1092 | 99.7 |
| arithmetic | 50000000 | native-O3 | 141.774 | 13 | 3688 | 1056 | 99.8 |
| arithmetic | 50000000 | vm | 9153.158 |  |  | 1500 | 100.0 |
| arithmetic | 100000000 | interp | 10197.322 |  |  | 4180 | 100.0 |
| arithmetic | 100000000 | c | 86.843 |  |  | 1080 | 99.1 |
| arithmetic | 100000000 | native-O0 | 622.085 | 16 | 2167 | 1136 | 99.9 |
| arithmetic | 100000000 | native-O1 | 348.252 | 11 | 1863 | 1136 | 99.8 |
| arithmetic | 100000000 | native-O2 | 345.318 | 11 | 1863 | 1100 | 99.8 |
| arithmetic | 100000000 | native-O3 | 281.081 | 13 | 3689 | 1044 | 99.9 |
| lcg | 0 | interp | 3.310 |  |  | 3656 | 79.6 |
| lcg | 0 | c | 0.340 |  |  | 4 | 36.4 |
| lcg | 0 | python | 11.358 |  |  | 10276 | 94.0 |
| lcg | 0 | native-O0 | 0.333 | 14 | 2047 | 4 | 35.5 |
| lcg | 0 | native-O1 | 0.334 | 10 | 1797 | 4 | 32.8 |
| lcg | 0 | native-O2 | 0.337 | 10 | 1797 | 4 | 37.8 |
| lcg | 0 | native-O3 | 0.329 | 9 | 1746 | 4 | 32.6 |
| lcg | 1000000 | interp | 88.474 |  |  | 4180 | 99.7 |
| lcg | 1000000 | c | 1.479 |  |  | 1084 | 72.4 |
| lcg | 1000000 | python | 192.061 |  |  | 10304 | 99.7 |
| lcg | 1000000 | native-O0 | 15.360 | 14 | 2053 | 1140 | 98.0 |
| lcg | 1000000 | native-O1 | 11.420 | 10 | 1803 | 1096 | 96.8 |
| lcg | 1000000 | native-O2 | 11.445 | 10 | 1803 | 1048 | 98.1 |
| lcg | 1000000 | native-O3 | 7.232 | 12 | 3348 | 1044 | 97.7 |
| lcg | 1000000 | vm | 164.949 |  |  | 1392 | 99.8 |
| lcg | 10000000 | interp | 869.788 |  |  | 6900 | 100.0 |
| lcg | 10000000 | c | 12.033 |  |  | 1080 | 96.8 |
| lcg | 10000000 | python | 1852.972 |  |  | 10236 | 100.0 |
| lcg | 10000000 | native-O0 | 149.727 | 14 | 2054 | 1048 | 99.9 |
| lcg | 10000000 | native-O1 | 110.444 | 10 | 1804 | 976 | 99.7 |
| lcg | 10000000 | native-O2 | 110.628 | 10 | 1804 | 1028 | 99.4 |
| lcg | 10000000 | native-O3 | 68.768 | 12 | 3350 | 1060 | 99.6 |
| lcg | 10000000 | vm | 1640.190 |  |  | 1340 | 100.0 |
| lcg | 50000000 | interp | 4324.679 |  |  | 4252 | 100.0 |
| lcg | 50000000 | c | 56.567 |  |  | 1136 | 99.6 |
| lcg | 50000000 | native-O0 | 746.445 | 14 | 2054 | 1084 | 100.0 |
| lcg | 50000000 | native-O1 | 549.636 | 10 | 1804 | 1132 | 99.9 |
| lcg | 50000000 | native-O2 | 549.615 | 10 | 1804 | 1136 | 99.9 |
| lcg | 50000000 | native-O3 | 342.397 | 12 | 3351 | 1096 | 99.4 |
| lcg | 50000000 | vm | 8781.539 |  |  | 1408 | 92.5 |
| lcg | 100000000 | interp | 8668.682 |  |  | 4180 | 92.8 |
| lcg | 100000000 | c | 112.822 |  |  | 1092 | 99.8 |
| lcg | 100000000 | native-O0 | 1493.027 | 14 | 2055 | 1136 | 100.0 |
| lcg | 100000000 | native-O1 | 1105.772 | 10 | 1805 | 1056 | 100.0 |
| lcg | 100000000 | native-O2 | 1102.121 | 10 | 1805 | 1104 | 99.9 |
| lcg | 100000000 | native-O3 | 682.680 | 12 | 3352 | 1092 | 99.9 |
| fibonacci | 0 | interp | 24.587 |  |  | 16352 | 97.4 |
| fibonacci | 0 | c | 0.442 |  |  | 4 | 45.6 |
| fibonacci | 0 | python | 18.501 |  |  | 10284 | 98.4 |
| fibonacci | 0 | native-O0 | 0.831 | 8 | 2058 | 1092 | 56.4 |
| fibonacci | 0 | native-O1 | 0.777 | 6 | 1772 | 1024 | 55.9 |
| fibonacci | 0 | native-O2 | 0.778 | 6 | 1772 | 4 | 86.9 |
| fibonacci | 0 | native-O3 | 0.767 | 6 | 1772 | 4 | 91.8 |
| fibonacci | 1000000 | interp | 22.981 |  |  | 15964 | 98.8 |
| fibonacci | 1000000 | c | 0.449 |  |  | 4 | 48.7 |
| fibonacci | 1000000 | python | 18.578 |  |  | 10192 | 98.3 |
| fibonacci | 1000000 | native-O0 | 0.836 | 8 | 2058 | 1128 | 54.4 |
| fibonacci | 1000000 | native-O1 | 0.789 | 6 | 1772 | 4 | 88.5 |
| fibonacci | 1000000 | native-O2 | 0.778 | 6 | 1772 | 4 | 89.6 |
| fibonacci | 1000000 | native-O3 | 0.779 | 6 | 1772 | 4 | 92.4 |
| fibonacci | 1000000 | vm | 80.905 |  |  | 1496 | 99.5 |
| fibonacci | 10000000 | interp | 23.918 |  |  | 15968 | 98.3 |
| fibonacci | 10000000 | c | 0.436 |  |  | 4 | 45.8 |
| fibonacci | 10000000 | python | 18.021 |  |  | 10196 | 98.7 |
| fibonacci | 10000000 | native-O0 | 0.841 | 8 | 2058 | 1056 | 55.2 |
| fibonacci | 10000000 | native-O1 | 0.765 | 6 | 1772 | 4 | 88.3 |
| fibonacci | 10000000 | native-O2 | 0.761 | 6 | 1772 | 4 | 90.4 |
| fibonacci | 10000000 | native-O3 | 0.764 | 6 | 1772 | 4 | 92.7 |
| fibonacci | 10000000 | vm | 81.277 |  |  | 1420 | 99.8 |
| fibonacci | 50000000 | interp | 24.317 |  |  | 16048 | 97.8 |
| fibonacci | 50000000 | c | 0.431 |  |  | 4 | 46.2 |
| fibonacci | 50000000 | native-O0 | 0.861 | 8 | 2058 | 1092 | 56.4 |
| fibonacci | 50000000 | native-O1 | 0.768 | 6 | 1772 | 4 | 89.7 |
| fibonacci | 50000000 | native-O2 | 0.809 | 6 | 1772 | 1092 | 57.4 |
| fibonacci | 50000000 | native-O3 | 0.774 | 6 | 1772 | 4 | 92.4 |
| fibonacci | 50000000 | vm | 81.148 |  |  | 1460 | 99.4 |
| fibonacci | 100000000 | interp | 24.014 |  |  | 15964 | 99.0 |
| fibonacci | 100000000 | c | 0.457 |  |  | 4 | 46.1 |
| fibonacci | 100000000 | native-O0 | 0.930 | 8 | 2058 | 1132 | 55.5 |
| fibonacci | 100000000 | native-O1 | 0.794 | 6 | 1772 | 4 | 90.6 |
| fibonacci | 100000000 | native-O2 | 0.771 | 6 | 1772 | 4 | 90.8 |
| fibonacci | 100000000 | native-O3 | 0.781 | 6 | 1772 | 4 | 93.2 |
| calls | 0 | interp | 2.563 |  |  | 4220 | 91.0 |
| calls | 0 | c | 0.331 |  |  | 4 | 33.1 |
| calls | 0 | python | 11.159 |  |  | 10336 | 94.6 |
| calls | 0 | native-O0 | 0.325 | 23 | 3122 | 4 | 32.5 |
| calls | 0 | native-O1 | 0.328 | 13 | 2511 | 4 | 33.9 |
| calls | 0 | native-O2 | 0.337 | 13 | 2511 | 4 | 35.6 |
| calls | 0 | native-O3 | 0.336 | 12 | 2460 | 320 | 34.0 |
| calls | 1000000 | interp | 260.332 |  |  | 69112 | 99.9 |
| calls | 1000000 | c | 1.897 |  |  | 1056 | 82.4 |
| calls | 1000000 | python | 237.722 |  |  | 10232 | 99.8 |
| calls | 1000000 | native-O0 | 11.009 | 23 | 3128 | 1028 | 95.2 |
| calls | 1000000 | native-O1 | 9.589 | 13 | 2517 | 1096 | 95.3 |
| calls | 1000000 | native-O2 | 6.243 | 13 | 2517 | 1084 | 92.8 |
| calls | 1000000 | native-O3 | 6.091 | 15 | 3874 | 1092 | 96.3 |
| calls | 1000000 | vm | 776.034 |  |  | 1444 | 99.9 |
| calls | 10000000 | interp | 3150.331 |  |  | 631640 | 100.0 |
| calls | 10000000 | c | 15.269 |  |  | 1024 | 97.4 |
| calls | 10000000 | python | 2208.144 |  |  | 10280 | 100.0 |
| calls | 10000000 | native-O0 | 91.279 | 23 | 3129 | 1096 | 99.3 |
| calls | 10000000 | native-O1 | 57.360 | 13 | 2518 | 1128 | 99.2 |
| calls | 10000000 | native-O2 | 62.491 | 13 | 2518 | 976 | 99.3 |
| calls | 10000000 | native-O3 | 58.611 | 15 | 3876 | 1056 | 99.0 |
| calls | 10000000 | vm | 7785.523 |  |  | 1416 | 100.0 |
| calls | 50000000 | interp | 14546.833 |  |  | 3131488 | 100.0 |
| calls | 50000000 | c | 76.168 |  |  | 1132 | 99.3 |
| calls | 50000000 | native-O0 | 453.979 | 23 | 3129 | 1044 | 99.9 |
| calls | 50000000 | native-O1 | 284.912 | 13 | 2518 | 1048 | 99.9 |
| calls | 50000000 | native-O2 | 291.294 | 13 | 2518 | 1044 | 99.8 |
| calls | 50000000 | native-O3 | 282.792 | 15 | 3877 | 1096 | 99.9 |
| calls | 50000000 | vm | 39034.634 |  |  | 1456 | 99.8 |
| calls | 100000000 | c | 191.195 |  |  | 1092 | 71.7 |
| calls | 100000000 | native-O0 | 1194.145 | 23 | 3130 | 1084 | 75.9 |
| calls | 100000000 | native-O1 | 750.559 | 13 | 2519 | 1128 | 75.4 |
| calls | 100000000 | native-O2 | 771.473 | 13 | 2519 | 1136 | 75.1 |
| calls | 100000000 | native-O3 | 732.963 | 15 | 3878 | 1052 | 75.2 |
| startup | 0 | interp | 4.377 |  |  | 6948 | 73.2 |
| startup | 0 | c | 1.612 |  |  | 4 | 36.6 |
| startup | 0 | python | 12.956 |  |  | 10276 | 84.8 |
| startup | 0 | native-O0 | 1.556 | 0 | 646 | 4 | 32.8 |
| startup | 0 | native-O1 | 1.549 | 0 | 563 | 4 | 37.1 |
| startup | 0 | native-O2 | 1.536 | 0 | 563 | 4 | 39.5 |
| startup | 0 | native-O3 | 1.543 | 0 | 563 | 4 | 35.7 |
| startup | 1000000 | interp | 3.828 |  |  | 3700 | 68.3 |
| startup | 1000000 | c | 1.547 |  |  | 4 | 1.3 |
| startup | 1000000 | python | 12.972 |  |  | 10184 | 33.7 |
| startup | 1000000 | native-O0 | 1.520 | 0 | 646 | 4 | 1.7 |
| startup | 1000000 | native-O1 | 1.530 | 0 | 563 | 4 | 37.7 |
| startup | 1000000 | native-O2 | 1.556 | 0 | 563 | 4 | 33.8 |
| startup | 1000000 | native-O3 | 1.532 | 0 | 563 | 4 | 35.9 |
| startup | 1000000 | vm | 1.775 |  |  | 4 | 60.4 |
| startup | 10000000 | interp | 4.029 |  |  | 4192 | 74.2 |
| startup | 10000000 | c | 1.624 |  |  | 4 | 40.5 |
| startup | 10000000 | python | 13.308 |  |  | 10352 | 31.5 |
| startup | 10000000 | native-O0 | 1.548 | 0 | 646 | 4 | 37.5 |
| startup | 10000000 | native-O1 | 1.526 | 0 | 563 | 4 | 36.8 |
| startup | 10000000 | native-O2 | 1.551 | 0 | 563 | 4 | 34.3 |
| startup | 10000000 | native-O3 | 1.552 | 0 | 563 | 4 | 38.1 |
| startup | 10000000 | vm | 1.830 |  |  | 4 | 69.5 |
| startup | 50000000 | interp | 4.029 |  |  | 4220 | 72.7 |
| startup | 50000000 | c | 1.560 |  |  | 4 | 39.8 |
| startup | 50000000 | native-O0 | 1.548 | 0 | 646 | 4 | 45.2 |
| startup | 50000000 | native-O1 | 1.594 | 0 | 563 | 4 | 40.8 |
| startup | 50000000 | native-O2 | 1.559 | 0 | 563 | 4 | 41.7 |
| startup | 50000000 | native-O3 | 1.596 | 0 | 563 | 4 | 42.9 |
| startup | 50000000 | vm | 1.790 |  |  | 4 | 64.4 |
| startup | 100000000 | interp | 3.895 |  |  | 3708 | 69.8 |
| startup | 100000000 | c | 1.563 |  |  | 4 | 41.5 |
| startup | 100000000 | native-O0 | 1.555 | 0 | 646 | 4 | 41.4 |
| startup | 100000000 | native-O1 | 1.565 | 0 | 563 | 4 | 38.8 |
| startup | 100000000 | native-O2 | 1.556 | 0 | 563 | 4 | 40.8 |
| startup | 100000000 | native-O3 | 1.558 | 0 | 563 | 4 | 41.9 |
| recursion | 0 | interp | 3.702 |  |  | 6956 | 71.3 |
| recursion | 0 | c | 1.550 |  |  | 4 | 42.3 |
| recursion | 0 | python | 13.197 |  |  | 10284 | 89.1 |
| recursion | 0 | native-O0 | 1.600 | 25 | 3578 | 4 | 42.0 |
| recursion | 0 | native-O1 | 1.551 | 17 | 3032 | 4 | 45.7 |
| recursion | 0 | native-O2 | 1.555 | 17 | 3032 | 4 | 42.6 |
| recursion | 0 | native-O3 | 1.583 | 16 | 2981 | 4 | 38.5 |
| recursion | 1000000 | interp | 1930.112 |  |  | 69204 | 76.1 |
| recursion | 1000000 | c | 14.728 |  |  | 1104 | 91.7 |
| recursion | 1000000 | python | 832.734 |  |  | 10308 | 76.8 |
| recursion | 1000000 | native-O0 | 117.366 | 25 | 3584 | 1128 | 61.8 |
| recursion | 1000000 | native-O1 | 100.313 | 17 | 3038 | 1092 | 73.1 |
| recursion | 1000000 | native-O2 | 100.298 | 17 | 3038 | 1100 | 72.2 |
| recursion | 1000000 | native-O3 | 93.120 | 19 | 5118 | 1132 | 71.8 |
| recursion | 1000000 | vm | 6799.494 |  |  | 1464 | 100.0 |
| recursion | 10000000 | interp | 14465.964 |  |  | 631616 | 100.0 |
| recursion | 10000000 | c | 131.108 |  |  | 1020 | 99.5 |
| recursion | 10000000 | python | 6242.219 |  |  | 10352 | 100.0 |
| recursion | 10000000 | native-O0 | 901.969 | 25 | 3585 | 1096 | 99.9 |
| recursion | 10000000 | native-O1 | 744.728 | 17 | 3039 | 1060 | 99.9 |
| recursion | 10000000 | native-O2 | 744.889 | 17 | 3039 | 980 | 99.9 |
| recursion | 10000000 | native-O3 | 667.694 | 19 | 5120 | 1132 | 99.9 |
| recursion | 10000000 | vm | 68408.327 |  |  | 1420 | 100.0 |
| recursion | 50000000 | interp | 71643.725 |  |  | 3131788 | 100.0 |
| recursion | 50000000 | c | 649.947 |  |  | 1092 | 99.9 |
| recursion | 50000000 | native-O0 | 4540.492 | 25 | 3585 | 1100 | 100.0 |
| recursion | 50000000 | native-O1 | 3705.148 | 17 | 3039 | 1096 | 100.0 |
| recursion | 50000000 | native-O2 | 3705.448 | 17 | 3039 | 1128 | 100.0 |
| recursion | 50000000 | native-O3 | 3341.163 | 19 | 5121 | 1100 | 100.0 |
| recursion | 50000000 | vm | timeout | | | | |
| recursion | 100000000 | c | 1298.118 |  |  | 1136 | 100.0 |
| recursion | 100000000 | native-O0 | 9072.931 | 25 | 3586 | 1044 | 100.0 |
| recursion | 100000000 | native-O1 | 7522.509 | 17 | 3040 | 1084 | 100.0 |
| recursion | 100000000 | native-O2 | 7488.479 | 17 | 3040 | 1096 | 100.0 |
| recursion | 100000000 | native-O3 | 6707.245 | 19 | 5122 | 1096 | 100.0 |
| arrays | 0 | interp | 3.226 |  |  | 3768 | 83.0 |
| arrays | 0 | native | unsupported | | | | |
| arrays | 0 | c | 0.332 |  |  | 4 | 34.5 |
| arrays | 0 | python | 11.583 |  |  | 10312 | 95.3 |
| arrays | 1000000 | interp | 210.279 |  |  | 6752 | 99.9 |
| arrays | 1000000 | native | unsupported | | | | |
| arrays | 1000000 | c | 3.944 |  |  | 1092 | 87.7 |
| arrays | 1000000 | python | 308.554 |  |  | 10212 | 99.9 |
| arrays | 1000000 | vm | 320.723 |  |  | 1460 | 99.8 |
| arrays | 10000000 | interp | 2087.256 |  |  | 6792 | 100.0 |
| arrays | 10000000 | native | unsupported | | | | |
| arrays | 10000000 | c | 34.414 |  |  | 1100 | 99.6 |
| arrays | 10000000 | python | 2994.418 |  |  | 10160 | 99.9 |
| arrays | 10000000 | vm | 3209.181 |  |  | 1504 | 100.0 |
| arrays | 50000000 | interp | 10387.188 |  |  | 6740 | 100.0 |
| arrays | 50000000 | native | unsupported | | | | |
| arrays | 50000000 | c | 170.674 |  |  | 1056 | 99.8 |
| arrays | 50000000 | vm | 16169.556 |  |  | 1500 | 100.0 |
| arrays | 100000000 | interp | 20791.551 |  |  | 6744 | 100.0 |
| arrays | 100000000 | native | unsupported | | | | |
| arrays | 100000000 | c | 339.590 |  |  | 1040 | 99.9 |
| allocation | 0 | interp | 3.151 |  |  | 3756 | 79.6 |
| allocation | 0 | native | unsupported | | | | |
| allocation | 0 | c | 0.334 |  |  | 4 | 35.9 |
| allocation | 0 | python | 11.335 |  |  | 10228 | 96.7 |
| allocation | 1000000 | interp | 397.950 |  |  | 287624 | 99.9 |
| allocation | 1000000 | native | unsupported | | | | |
| allocation | 1000000 | c | 4.542 |  |  | 1040 | 88.4 |
| allocation | 1000000 | python | 318.141 |  |  | 10244 | 99.8 |
| allocation | 1000000 | vm | 406.928 |  |  | 1392 | 99.9 |
| allocation | 10000000 | interp | 4005.760 |  |  | 2818992 | 100.0 |
| allocation | 10000000 | native | unsupported | | | | |
| allocation | 10000000 | c | 41.659 |  |  | 1128 | 98.5 |
| allocation | 10000000 | python | 2949.050 |  |  | 10272 | 100.0 |
| allocation | 10000000 | vm | 4100.688 |  |  | 1416 | 100.0 |
| allocation | 50000000 | native | unsupported | | | | |
| allocation | 50000000 | c | 222.563 |  |  | 1100 | 99.9 |
| allocation | 50000000 | vm | 20457.024 |  |  | 1340 | 100.0 |
| allocation | 100000000 | native | unsupported | | | | |
| allocation | 100000000 | c | 422.507 |  |  | 1088 | 99.9 |
