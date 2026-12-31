// repr(C)/repr(packed)/repr(align(N)) layout queries and raw field access.
#[repr(C)]
struct Mixed { flag: Bool, value: Int, tag: Bool }

#[repr(C)]
struct CHeader { kind: Int, flags: Bool, size: Int }

#[repr(packed)]
struct Packed { flag: Bool, value: Int, tag: Bool }

#[repr(C, align(16))]
struct Aligned { x: Int }

fn main() {
    println("prims {} {} {} {} {}", size_of::<Int>(), size_of::<Float>(), size_of::<Bool>(), size_of::<Unit>(), size_of::<*const Int>())
    println("aligns {} {} {} {}", align_of::<Int>(), align_of::<Float>(), align_of::<Bool>(), align_of::<*mut Int>())
    println("mixed {} {} {} {} {}", size_of::<Mixed>(), align_of::<Mixed>(), offset_of::<Mixed>("flag"), offset_of::<Mixed>("value"), offset_of::<Mixed>("tag"))
    println("packed {} {} {} {} {}", size_of::<Packed>(), align_of::<Packed>(), offset_of::<Packed>("flag"), offset_of::<Packed>("value"), offset_of::<Packed>("tag"))
    println("aligned {} {} {}", size_of::<Aligned>(), align_of::<Aligned>(), offset_of::<Aligned>("x"))
    println("header {} {} {} {}", size_of::<CHeader>(), offset_of::<CHeader>("kind"), offset_of::<CHeader>("flags"), offset_of::<CHeader>("size"))

    var h = CHeader { kind: 1, flags: false, size: 10 }
    unsafe {
        let base: *mut Int = addr_of_mut(h.kind)
        *base = 2
        let flags: *mut Bool = (base as *mut Int as *mut Bool).byte_add(offset_of::<CHeader>("flags"))
        *flags = true
        let size: *mut Int = base.byte_add(offset_of::<CHeader>("size"))
        *size = 64
        println("raw fields {} {} {}", h.kind, h.flags, h.size)
    }
    println("header {} {} {}", h.kind, h.flags, h.size)

    var p = Packed { flag: true, value: 7, tag: false }
    unsafe {
        let base: *mut Bool = addr_of_mut(p.flag)
        let value: *mut Int = (base as *mut Bool as *mut Int).byte_add(offset_of::<Packed>("value"))
        *value = 70
        let tag: *mut Bool = (base as *mut Bool as *mut Int as *mut Bool).byte_add(offset_of::<Packed>("tag"))
        *tag = true
    }
    println("packed fields {} {} {}", p.flag, p.value, p.tag)
}
