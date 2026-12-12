total = 0
i = 1
while i <= 20000:
    total = total + ((i ** 3) % 1000007)
    i = i + 1
print(total)
