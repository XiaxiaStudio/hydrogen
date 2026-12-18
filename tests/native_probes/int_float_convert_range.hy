// 探针：int(Float) 越界应 panic（参考：Float value is out of Int range），原生不得饱和
fn main() {
    println("big={}", int(1e30))
}
