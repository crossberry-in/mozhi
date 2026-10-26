a = []
i = 0
while i < 100000:
    a.append(i)
    i = i + 1
s = 0
for v in a:
    s = s + v
print(s)
