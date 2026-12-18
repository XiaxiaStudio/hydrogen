import java.util.Arrays;

public class SortBench {
    public static void main(String[] args) {
        final int n = 2000000;
        int[] arr = new int[n];
        long x = 123456789L;
        for (int i = 0; i < n; i++) {
            x = (x * 48271L) % 2147483647L;
            arr[i] = (int) x;
        }
        Arrays.sort(arr);
        long checksum = 0;
        for (int i = 0; i < n; i++) {
            checksum = (checksum + (long) (i + 1) * arr[i]) % 1000000007L;
        }
        System.out.println(checksum);
    }
}
