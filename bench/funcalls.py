def add(a, b):
    return a + b
acc = 0
i = 0
while i < 200000:
    acc = add(acc, 2)
    i = i + 1
print(acc)
