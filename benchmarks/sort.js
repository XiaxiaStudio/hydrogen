const n = 2000000;
const arr = [];
let x = 123456789;
for (let i = 0; i < n; i++) {
  x = (x * 48271) % 2147483647;
  arr.push(x);
}
arr.sort((a, b) => a - b);
let checksum = 0;
for (let i = 0; i < n; i++) {
  checksum = (checksum + (i + 1) * arr[i]) % 1000000007;
}
console.log(checksum);
