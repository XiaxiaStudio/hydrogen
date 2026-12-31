// Compile-time size_of / align_of / offset_of for primitives, defaults, generics, reprs.
struct Slot<T> { value: T, tag: Bool }
struct Default { a: Bool, b: Int }
struct Empty {}

#[repr(C)]
struct Point { x: Int, y: Int }

#[repr(C)]
struct Pair<T> { left: T, right: T }

#[repr(C)]
struct Path { start: Point, end: Point, closed: Bool }

fn main() {
    println("prims {} {} {} {} {}", size_of::<Bool>(), align_of::<Bool>(), size_of::<Int>(), size_of::<Unit>(), align_of::<Unit>())
    println("handles {} {} {} {} {}", size_of::<String>(), size_of::<Array<Int>>(), size_of::<Map<Int, Int>>(), size_of::<Box<Int>>(), size_of::<Option<Int>>())
    println("ptrs {} {} {} {}", size_of::<*const Int>(), align_of::<*mut Int>(), size_of::<*const Bool>(), align_of::<*mut Float>())
    println("empty {} {}", size_of::<Empty>(), align_of::<Empty>())
    println("default {} {} {} {} {}", size_of::<Default>(), align_of::<Default>(), offset_of::<Default>("a"), offset_of::<Default>("b"), offset_of::<Slot<Int>>("tag"))
    println("slot {} {} {} {}", size_of::<Slot<Bool>>(), size_of::<Slot<Int>>(), offset_of::<Slot<Bool>>("value"), offset_of::<Slot<Bool>>("tag"))
    println("pair {} {} {} {}", size_of::<Pair<Bool>>(), align_of::<Pair<Bool>>(), offset_of::<Pair<Bool>>("left"), offset_of::<Pair<Bool>>("right"))
    println("pair-int {} {} {} {}", size_of::<Pair<Int>>(), align_of::<Pair<Int>>(), offset_of::<Pair<Int>>("left"), offset_of::<Pair<Int>>("right"))
    println("path {} {} {} {} {}", size_of::<Path>(), align_of::<Path>(), offset_of::<Path>("start"), offset_of::<Path>("end"), offset_of::<Path>("closed"))
}
