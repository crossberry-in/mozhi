# Converted at build/run time by the mozhi python frontend (subset v0.1).
def add(a, b):
    return a + b

def square(x):
    return x * x

def fib(n):
    if n < 2:
        return n
    a = 0
    b = 1
    for i in range(2, n + 1):
        t = a + b
        a = b
        b = t
    return b
