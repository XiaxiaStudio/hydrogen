public class LoopSum {
    public static void main(String[] args) {
        final long n = 50000000L;
        long s = 0;
        for (long i = 1; i <= n; i++) {
            s += i;
        }
        System.out.println(s);
    }
}
