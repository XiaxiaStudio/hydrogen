// 探针：Channel 值语义（Float 位模式、聚合元素经 clone_fn 深拷贝、Option 负载与关闭排空）
struct P { a: Int, b: String }

fn main() {
    let cf: Channel<Float> = channel()
    cf.send(1.5)
    cf.send(2.25)
    println("f={} {}", cf.recv(), cf.recv())
    let caf: Channel<Array<Int>> = channel()
    var arr = [1, 2, 3]
    caf.send(arr)
    arr.push(9)
    let got = caf.recv()
    println("arr={}", got)
    let cs: Channel<P> = channel()
    let p = P { a: 7, b: "hi" }
    cs.send(p)
    let q = cs.recv()
    println("p={} {}", q.a, q.b)
    let co: Channel<Option<Int>> = channel()
    co.send(Option::Some(5))
    co.send(Option::None)
    println("o={} {}", co.recv(), co.recv())
    let cb: Channel<Bool> = channel(1)
    println("ts={} {}", cb.try_send(true), cb.try_send(false))
    println("b={}", cb.recv())
    cb.close()
    println("closed={} empty={}", cb.is_closed(), cb.is_empty())
}
