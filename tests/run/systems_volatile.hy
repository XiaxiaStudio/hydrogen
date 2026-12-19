// Volatile reads/writes lower to real ldr/str (ldrb/strb for Bool) accesses.
struct Register { status: Int, ready: Bool, level: Float }

fn main() {
    var ticks = 0
    var ready = false
    var level = 0.0
    unsafe {
        let tp: *mut Int = addr_of_mut(ticks)
        tp.write_volatile(41)
        let a = tp.read_volatile()
        tp.write_volatile(a + 1)
        println("ticks {} {}", a, tp.read_volatile())
        let rp: *mut Bool = addr_of_mut(ready)
        rp.write_volatile(true)
        println("ready {}", rp.read_volatile())
        let lp: *mut Float = addr_of_mut(level)
        lp.write_volatile(2.5)
        println("level {}", lp.read_volatile())
    }
    println("final {} {} {}", ticks, ready, level)

    var reg = Register { status: 0, ready: false, level: 1.0 }
    unsafe {
        let sp: *mut Int = addr_of_mut(reg.status)
        sp.write_volatile(7)
        let rp: *mut Bool = addr_of_mut(reg.ready)
        rp.write_volatile(true)
        let lp: *mut Float = addr_of_mut(reg.level)
        lp.write_volatile(3.5)
    }
    println("reg {} {} {}", reg.status, reg.ready, reg.level)
}
