// float_text::shortest_digits takes ryu_digits in the range that covers and
// the runtime's exact_digits elsewhere. Both have to give the same digits and
// point, with no zero at either end, on both sides of each end of the range:
// random bit patterns; every exponent with the mantissas next to a power of
// two; powers of ten, which end in zeros, and their neighbours; whole numbers
// with zeros at the end; and quarters halfway between two shortest forms.
import std;

struct Tally { fast: i64 = 0, exact: i64 = 0, wrong: i64 = 0 }

extern pure fn ldexp(x: f64, e: i32) -> f64;

fn check(x: f64, t: Tally&) {
    if x == 0.0 || x - x != 0.0 { return; }
    var a: u8[17] = [0; 17];
    var b: u8[17] = [0; 17];
    var point = 0;
    var want_point = 0;
    let len = float_text::shortest_digits(x, a[..], point);
    let want = float_text::exact_digits(x, b[..], want_point);
    var c: u8[17] = [0; 17];
    let n, p = float_text::ryu_digits(x, c[..]);
    if n > 0 { t.fast += 1; } else { t.exact += 1; }
    if len != want || point != want_point || a[..len] != b[..want] || a[0] == '0' ||
       a[len - 1] == '0' {
        t.wrong += 1;
        print("wrong digits for ", x);
    }
}

// x and the doubles on either side of it.
fn around(x: f64, t: Tally&) {
    let bits = float_text::bits_of(x);
    for d in -2..3 { check(from_bits(bits + d as! u64), t); }
}

fn from_bits(b: u64) -> f64 {
    let e = ((b >> 52) & 0x7FF) as! i64;
    let frac = (b & 0xFFFFFFFFFFFFF) as! i64;
    if e == 0x7FF { return 1.0 / 0.0; }
    let v = if e == 0 { ldexp(frac, -1074) } else { ldexp(frac + 4503599627370496, (e - 1075) as! i32) };
    return if b >> 63 != 0 { -v } else { v };
}

fn show(name: u8[:], t: Tally) {
    print(name, ": ", t.fast, " fast, ", t.exact, " exact, ", t.wrong, " wrong");
}

fn main() {
    var r = rng { 11 };
    var bits = Tally {};
    for i in 20000 { check(from_bits(r.rand_u64()), bits); }
    show("random bits", bits);

    var inside = Tally {};
    for i in 40000 {
        let e = (980 + r.rand_int(100)) as! u64;
        check(from_bits((r.rand_u64() & 0x800FFFFFFFFFFFFF) | (e << 52)), inside);
    }
    show("random near the range", inside);

    var exponents = Tally {};
    for e in 1..2047 { around(from_bits((e as! u64) << 52), exponents); }
    show("powers of two", exponents);

    var tens = Tally {};
    for e in -307..309 {
        var text: u8[>..] = [];
        format(text, "1e", e);
        let v, ok = parse_flt(text);
        assert(ok);
        around(v, tens);
    }
    show("powers of ten", tens);

    var whole = Tally {};
    for i in 1..2001 {
        var v = i as f64;
        for z in 14 { check(v, whole); v *= 10.0; }
    }
    show("whole numbers with zeros", whole);

    var ties = Tally {};
    for i in 2000 {
        let m = (r.rand_u64() >> 14) as! i64;
        for k in 6 { check(m + ldexp(1.0, -k as! i32), ties); }
        check(m / 4.0 + 562949953421312.0, ties);
    }
    show("near ties", ties);
}
