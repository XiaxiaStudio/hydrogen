public class Sieve {
    static long countPrimes(long n) {
        boolean[] isPrime = new boolean[(int) (n + 1)];
        for (int i = 0; i <= n; i++) isPrime[i] = true;
        isPrime[0] = false;
        if (n >= 1) isPrime[1] = false;
        for (long p = 2; p * p <= n; p++) {
            if (isPrime[(int) p]) {
                for (long j = p * p; j <= n; j += p) {
                    isPrime[(int) j] = false;
                }
            }
        }
        long count = 0;
        for (int i = 2; i <= n; i++) {
            if (isPrime[i]) count++;
        }
        return count;
    }

    public static void main(String[] args) {
        System.out.println(countPrimes(10000000L));
    }
}
