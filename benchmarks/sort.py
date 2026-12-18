n = 2000000
arr = []
x = 123456789
for i in range(n):
    x = (x * 48271) % 2147483647
    arr.append(x)
arr.sort()
checksum = 0
for i in range(n):
    checksum = (checksum + (i + 1) * arr[i]) % 1000000007
print(checksum)
