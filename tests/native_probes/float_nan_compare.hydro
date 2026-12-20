// 探针：NaN 参与浮点比较与 min/max 时的 IEEE 语义（对照 C++ 参考）
fn main() {
    let z = 0.0
    let nan = z / z
    println("1<nan={} 1<=nan={} 1>nan={} 1>=nan={} 1==nan={} 1!=nan={}",
        1.0 < nan, 1.0 <= nan, 1.0 > nan, 1.0 >= nan, 1.0 == nan, 1.0 != nan)
    println("nan<1={} nan<=1={} nan>1={} nan>=1={} nan==1={} nan!=1={}",
        nan < 1.0, nan <= 1.0, nan > 1.0, nan >= 1.0, nan == 1.0, nan != 1.0)
    println("nan<nan={} nan<=nan={} nan>nan={} nan>=nan={} nan==nan={} nan!=nan={}",
        nan < nan, nan <= nan, nan > nan, nan >= nan, nan == nan, nan != nan)
    println("min(nan,1)==1={} min(1,nan)!=1={} max(nan,1)==1={} max(1,nan)!=1={}",
        min(nan, 1.0) == 1.0, min(1.0, nan) != 1.0, max(nan, 1.0) == 1.0, max(1.0, nan) != 1.0)
}
