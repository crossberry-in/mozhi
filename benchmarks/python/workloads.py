#!/usr/bin/env python3
"""Algorithm reference: positive bounded integers, exact output on stdout."""
import sys


def add(a, b):
    return (a + b) % 1000000007


def recurse(depth, seed):
    if depth <= 0:
        return seed
    return recurse(depth - 1, (seed + depth) % 65521)


def execute(workload, n):
    i = 0
    total = 0
    if workload == 'startup':
        return 0
    if workload == 'loops':
        while i < n:
            total = total + 1
            i = i + 1
    elif workload == 'arithmetic':
        while i < n:
            total = (total * 33 + i) % 1000000007
            i = i + 1
    elif workload == 'calls':
        while i < n:
            total = add(total, i)
            i = i + 1
    elif workload == 'recursion':
        while i < n:
            total = (total + recurse(8, i % 97)) % 1000000007
            i = i + 1
    elif workload == 'arrays':
        data = []
        while i < 256:
            data.append(0)
            i = i + 1
        i = 0
        while i < n:
            j = i % 256
            data[j] = (data[j] + i) % 1009
            total = (total + data[j]) % 1000000007
            i = i + 1
    elif workload == 'objects':
        data = {'x': 1, 'y': 2}
        while i < n:
            data['x'] = (data['x'] + data['y'] + i) % 1009
            total = (total + data['x']) % 1000000007
            i = i + 1
    elif workload == 'strings':
        text = ''
        while i < n:
            text = text + 'x'
            if len(text) == 64:
                total = total + len(text)
                text = ''
            i = i + 1
        total = total + len(text)
    elif workload == 'fibonacci':
        a, b = 0, 1
        while i < n:
            next_value = (a + b) % 1000000007
            a = b
            b = next_value
            i = i + 1
        total = a
    elif workload == 'primes':
        candidate = 2
        while candidate <= n:
            prime = True
            divisor = 2
            while divisor * divisor <= candidate:
                if candidate % divisor == 0:
                    prime = False
                    break
                divisor = divisor + 1
            if prime:
                total = total + 1
            candidate = candidate + 1
    elif workload == 'allocation':
        while i < n:
            data = [i % 97, i % 89, i % 83]
            total = (total + data[0] + data[1] + data[2]) % 1000000007
            i = i + 1
    elif workload == 'fileio':
        while i < n:
            with open('workload-io.txt', 'w', encoding='utf-8') as file:
                file.write('abcdefghij')
            with open('workload-io.txt', encoding='utf-8') as file:
                total = total + len(file.read())
            i = i + 1
    else:
        raise ValueError(workload)
    return total


if __name__ == '__main__':
    print(execute(sys.argv[1], int(sys.argv[2])))
