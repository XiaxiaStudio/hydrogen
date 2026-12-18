const n = 10000000;
const isPrime = new Uint8Array(n + 1);
isPrime.fill(1);
isPrime[0] = isPrime[1] = 0;
for (let p = 2; p * p <= n; p++) {
  if (isPrime[p]) {
    for (let j = p * p; j <= n; j += p) isPrime[j] = 0;
  }
}
let count = 0;
for (let i = 2; i <= n; i++) if (isPrime[i]) count++;
console.log(count);
