// error: variable B may be used before it is assigned: globals initialize in declaration order
// A function that A's initializer calls reads B, whose initializer runs
// after A's (§11.1). That B's value is all zero bytes, which its storage
// starts as and nothing writes, does not allow it.
var A: i64      = f(1);
var B: i64[300] = [0; 300];
fn f(i: i64) -> i64 { return B[i]; }
fn main() { print(A); }
