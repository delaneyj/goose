// par-test
// Integer reductions under |, & and ^ of bytes looked up in 16-byte tables,
// in loops lowered to lanes: every lane accumulates its own from the
// operator's identity, and the lanes are folded into the variable, which
// keeps what it held. Lengths around every register width, conditions,
// several reductions in one loop, results wider than the bytes, statements
// run lane by lane, loops in the body and a variable reached from another function.
import std;

const LUT: u8[16] = [7, 3, 1, 17, 9, 73, 213, 255, 32, 13, 95, 43, 120, 89, 0, 4];
// One bit clear in each, for &, and one set, for |.
const CLEAR: u8[16] = [254, 253, 251, 247, 239, 223, 191, 127, 255, 255, 255, 255, 255, 255, 255, 255];
const SET: u8[16] = [1, 2, 4, 8, 16, 32, 64, 128, 0, 0, 0, 0, 0, 0, 0, 0];

fn combined(src: const u8[:]) -> u8 {
    var flags: u8 = 0;
    simd for b in src { flags |= SET[b & 15]; }
    return flags;
}

fn kept(src: const u8[:], start: u8) -> u8 {
    var left = start;
    simd for i in src.len { left &= CLEAR[src[i] >> 4]; }
    return left;
}

fn parity(src: const u8[:], start: i8) -> i8 {
    var x = start;
    simd for b in src { x ^= (LUT[b & 15] >> 1) as! i8; }
    return x;
}

// Three at once, two of them wider, under conditions and past a continue.
fn several(src: const u8[:], table: const u8[16]&) -> u32, u16, u8 {
    var a: u32 = 1 << 31;
    var b: u16 = 0xFFFF;
    var c: u8 = 0;
    simd for i in src.len {
        let v = src[i];
        if v & 3 == 0 { continue; }
        let t = table[v >> 4];
        a |= (t as u32) << 9;
        if v > 100 { b &= (t as u16) << 3 | 0x8000; } else { c ^= t; }
    }
    return a, b, c;
}

// A division by a value of the lanes, for those that are on.
fn divided(src: const u8[:]) -> u8 {
    var c: u8 = 0;
    simd for i in src.len {
        let t = LUT[src[i] & 15];
        if src[i] > 9 { c ^= t / src[i] | t; }
    }
    return c;
}

// A match runs lane by lane, on each lane's own copy of the accumulator.
fn matched(src: const u8[:]) -> u8 {
    var c: u8 = 3;
    simd for v in src {
        let t = LUT[v >> 4];
        if v & 1 == 0 { continue; }
        match t & 3 { 0 => { c ^= 16; }, 1 => { c ^= t; }, _ => { if v > 77 { c ^= v; } }, }
    }
    return c;
}

// The accumulation is in loops of the body's own, plain and marked.
fn inner(src: const u8[:]) -> u8, u8 {
    var c: u8 = 0;
    var d: u8 = 255;
    simd for i in src.len {
        for k in src[i] & 3 { c ^= LUT[(src[i] >> k) & 15]; }
        simd for k in 3 { d &= CLEAR[(src[i] >> k) & 15] | 6; }
    }
    return c, d;
}

// The variable is the enclosing function's, and so reached by a pointer.
fn captured(src: const u8[:]) -> u8 {
    var flags: u8 = 64;
    fn run() { simd for b in src { flags ^= LUT[b & 15]; } }
    run();
    run();
    run();
    return flags;
}

fn threads(src: const u8[:]) -> u8, u8 {
    var flags: u8 = 0;
    var x: u8 = 5;
    par simd for b in src {
        flags |= SET[b & 15];
        x ^= LUT[b >> 4];
    }
    return flags, x;
}

// Only lanes that are on are checked.
fn guarded(src: const u8[:]) -> u8 {
    var x: u8 = 0;
    simd for b in src { if b < 16 { x ^= LUT[b]; } }
    return x;
}

fn check(src: const u8[:], start: u8) {
    var set: u8 = 0;
    var left = start;
    var x = start as! i8;
    var a: u32 = 1 << 31;
    var b: u16 = 0xFFFF;
    var c: u8 = 0;
    var d: u8 = 0;
    var once: u8 = 0;
    var by_match: u8 = 3;
    var in1: u8 = 0;
    var in2: u8 = 255;
    var high: u8 = 5;
    var low: u8 = 0;
    for v in src {
        set |= SET[v & 15];
        left &= CLEAR[v >> 4];
        x ^= (LUT[v & 15] >> 1) as! i8;
        once ^= LUT[v & 15];
        high ^= LUT[v >> 4];
        if v < 16 { low ^= LUT[v]; }
        for k in v & 3 { in1 ^= LUT[(v >> k) & 15]; }
        for k in 3 { in2 &= CLEAR[(v >> k) & 15] | 6; }
        if v & 1 == 1 {
            let t = LUT[v >> 4];
            if t & 3 == 0 { by_match ^= 16; }
            else if t & 3 == 1 { by_match ^= t; }
            else if v > 77 { by_match ^= v; }
        }
        if v > 9 { d ^= LUT[v & 15] / v | LUT[v & 15]; }
        if v & 3 == 0 { continue; }
        let t = LUT[v >> 4];
        a |= (t as u32) << 9;
        if v > 100 { b &= (t as u16) << 3 | 0x8000; } else { c ^= t; }
    }
    assert(combined(src) == set);
    assert(kept(src, start) == left);
    assert(parity(src, start as! i8) == x);
    let a1, b1, c1 = several(src, LUT);
    assert(a1 == a && b1 == b && c1 == c);
    assert(divided(src) == d);
    assert(matched(src) == by_match);
    let c2, d2 = inner(src);
    assert(c2 == in1 && d2 == in2);
    assert(captured(src) == 64 ^ once);
    let s1, x1 = threads(src);
    assert(s1 == set && x1 == high);
    assert(guarded(src) == low);
}

fn main() {
    var src: u8[1100] = [0; 1100];
    for i in src.len { src[i] = (i * 73 % 256) as! u8; }
    for n in 132 { check(src[..n], 127); check(src[n..2 * n], 77); }
    check(src, 127);
    // One element that matters, at every place of every length.
    for n in 1..131 {
        for i in n { src[i] = 0xFF; }
        assert(combined(src[..n]) == 0);
        for i in n {
            src[i] = 0x35;
            assert(combined(src[..n]) == 32);
            assert(kept(src[..n], 0xFF) == 247);
            assert(captured(src[..n]) == 64 ^ (if n % 2 == 0 { 4 } else { 0 }) ^ 73);
            src[i] = 0xFF;
        }
    }
    print("ok");
}
