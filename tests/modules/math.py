# Helper module used by tests/py_import.test.mz
def add(a, b):
    return a + b

def square(x):
    return x * x

def classify(n):
    if n > 10:
        return "big"
    elif n > 5:
        return "mid"
    else:
        return "small"

def total(items):
    s = 0
    for x in items:
        s += x
    return s

def countdown(n):
    out = []
    for i in range(n, 0, -1):
        push(out, i)
    return out
