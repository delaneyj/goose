// Globals of zeros, which get no initializer, in a worker's copy of the
// spawning instance's globals (§11.2): a worker starts from zeros where main
// has written nothing and from what main wrote before the spawn, its writes
// stay its own, and what main writes while it runs does not reach it.
// Deterministic: a worker reports before main writes, and waits for main's
// word before it reads again.
struct Cell { a: i32, b: f64 }
struct Ready { n: i64 }
struct Go { n: i64 }

var count:  i64        = 0;
var table:  i64[1000]  = [0; 1000];
var cells:  Cell[200]  = [Cell { a: 0, b: 0.0 }; 200];
var stack:  i64[..100] = [];
var signed: f64[300]   = [-0.0; 300];   // Not zero bytes: initialized.

fn show(who: u8[:]) {
    var sum = 0;
    for x in table { sum += x; }
    print(who, ": ", count, " ", sum, " ", cells[199], " ", stack, " ", 1.0 / signed[299]);
}

fn change(k: i64) {
    count += k;
    table[999] += k;
    cells[199].a += k as! i32;
    stack.push(k);
    signed[299] = 0.5;
}

thread_fn worker(k: i64) {
    show("worker starts");
    change(k);
    qput(Ready { n: k });
    let go = qget<Go>();
    show("worker ends");
}

fn run(k: i64) {
    let t = thread_spawn(worker, k);
    let ready = qget<Ready>();
    show("main sees");
    change(1);
    qput(Go { n: k });
    thread_wait(t);
    show("main ends");
}

fn main() {
    run(10);
    run(20);
}
