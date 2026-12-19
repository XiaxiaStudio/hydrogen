// Lazy iterator pull counts and early-exit semantics: consumers stop pulling
// when they have their answer, adapters stop at the shortest/limit, `rev()`
// eagerly materializes, and `for ... break` stops the source.
fn drain(ch: Channel<Int>) -> Array<Int> {
    var out: Array<Int> = []
    while let Option::Some(v) = ch.try_recv() {
        out.push(v)
    }
    out
}

fn main() {
    // take(0) never pulls the source
    let ch: Channel<Int> = channel()
    let z = (0..5).iter().map(|x| { ch.send(x); x }).take(0).collect()
    println("take0 {} pulled {}", z, drain(ch))

    // skip(n).take(m) pulls n+m elements; skip past the end pulls everything
    let ch2: Channel<Int> = channel()
    let st = (0..10).iter().map(|x| { ch2.send(x); x }).skip(3).take(2).collect()
    println("skip_take {} pulled {}", st, drain(ch2))
    let ch3: Channel<Int> = channel()
    let sb = (0..4).iter().map(|x| { ch3.send(x); x }).skip(9).collect()
    println("skip_big {} pulled {}", sb, drain(ch3))

    // find / any / all / nth stop as soon as possible
    let ch4: Channel<Int> = channel()
    let fv = (0..10).iter().map(|x| { ch4.send(x); x }).find(|x| x == 2).unwrap()
    println("find {} pulled {}", fv, drain(ch4))
    let ch5: Channel<Int> = channel()
    let av = (0..10).iter().map(|x| { ch5.send(x); x }).any(|x| x == 1)
    println("any {} pulled {}", av, drain(ch5))
    let ch6: Channel<Int> = channel()
    let al = (0..10).iter().map(|x| { ch6.send(x); x }).all(|x| x < 2)
    println("all {} pulled {}", al, drain(ch6))
    let ch7: Channel<Int> = channel()
    let nv = (0..10).iter().map(|x| { ch7.send(x); x }).nth(2).unwrap()
    println("nth {} pulled {}", nv, drain(ch7))
    let ch8: Channel<Int> = channel()
    let nv2 = (0..10).iter().map(|x| { ch8.send(x); x }).nth(9).unwrap()
    println("nth last {} pulled {}", nv2, drain(ch8))

    // adapter-internal early exit: filter_map stops at the first match
    let ch9: Channel<Int> = channel()
    let fm = (0..10).iter().map(|x| { ch9.send(x); x }).filter_map(|x| if x % 3 == 2 { Option::Some(x) } else { Option::None }).take(1).collect()
    println("fmap {} pulled {}", fm, drain(ch9))

    // rev() is eager: mapping side effects happen before any consumption;
    // take(0) after rev() still materializes the whole source.
    let ch10: Channel<Int> = channel()
    let r = (0..4).iter().map(|x| { ch10.send(x); x }).rev()
    let before = drain(ch10)
    println("rev before {} collect {}", before, r.collect())
    let ch11: Channel<Int> = channel()
    let rz = (0..4).iter().map(|x| { ch11.send(x); x }).rev().take(0).collect()
    println("rev take0 {} pulled {}", rz, drain(ch11))

    // zip pulls the left side once past the end of the shorter right side
    let chl: Channel<Int> = channel()
    let chr: Channel<Int> = channel()
    let zl = (0..5).iter().map(|x| { chl.send(x); x }).zip( (0..2).iter().map(|x| { chr.send(x); x })).collect()
    println("zip {} left {} right {}", zl.map(|p| p.first * 10 + p.second), drain(chl), drain(chr))
    let chl2: Channel<Int> = channel()
    let chr2: Channel<Int> = channel()
    let zl2 = (0..2).iter().map(|x| { chl2.send(x); x }).zip( (0..5).iter().map(|x| { chr2.send(x); x })).collect()
    println("zip2 {} left {} right {}", zl2.map(|p| p.first * 100 + p.second), drain(chl2), drain(chr2))
    let chl3: Channel<Int> = channel()
    let chr3: Channel<Int> = channel()
    let zl3 = (0..5).iter().map(|x| { chl3.send(x); x }).zip( (0..3).iter().map(|x| { chr3.send(x); x }).take(0)).collect()
    println("zip3 {} left {} right {}", zl3, drain(chl3), drain(chr3))

    // chain switches to the second iterator only after the first is exhausted
    let cha: Channel<Int> = channel()
    let chb: Channel<Int> = channel()
    let cs = (0..2).iter().map(|x| { cha.send(x); x }).chain( (10..12).iter().map(|x| { chb.send(x); x })).take(3).collect()
    println("chain {} a {} b {}", cs, drain(cha), drain(chb))

    // for-loop break/continue stop pulling from the source
    let chf: Channel<Int> = channel()
    var last = -1
    for x in (0..10).iter().map(|x| { chf.send(x); x * 2 }).filter(|x| x >= 4) {
        last = x
        if x >= 8 { break }
    }
    println("for {} pulled {}", last, drain(chf))

    // count / fold / reduce / last consume everything
    let chc: Channel<Int> = channel()
    let cnt = (0..5).iter().map(|x| { chc.send(x); x }).count()
    println("count {} pulled {}", cnt, drain(chc))
    let chd: Channel<Int> = channel()
    let fd = (0..4).iter().map(|x| { chd.send(x); x }).fold(0, |a, x| a + x)
    println("fold {} pulled {}", fd, drain(chd))
    let che: Channel<Int> = channel()
    let lst = (0..4).iter().map(|x| { che.send(x); x }).last().unwrap()
    println("last {} pulled {}", lst, drain(che))

    // empty sources never pull their maps
    let chz: Channel<Int> = channel()
    let emp: Array<Int> = []
    println("empty {} {} {} {}", emp.iter().map(|x| { chz.send(x); x }).any(|x| x > 0), emp.iter().map(|x| { chz.send(x); x }).all(|x| x > 0), emp.iter().map(|x| { chz.send(x); x }).find(|x| x > 0).is_none(), drain(chz))
}
