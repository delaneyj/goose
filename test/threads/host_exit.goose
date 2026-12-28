// A library for the C host test/threads/host_exit.c (run_tests.py's
// host_exit task): the host starts it with goose_init, calls its exports,
// ends it with goose_exit and starts it again, each start running main over
// fresh globals and an empty queue; and once ends it while a worker still
// runs, which is a runtime error. As a fixture, main runs once.

struct Note { n: i64 }
struct Stop { n: i64 }

var calls: i64;
var seen: i64[>..] = [];

// Changed by every run and built again at the next start, over what the last
// run left: the zeros too, which a program that starts only once does not
// write (docs/implementation.md §6.3).
var zeros:  i64[1000] = [0; 1000];
var sevens: i64[1000] = [7; 1000];

// Never gets its Stop: a worker that runs for as long as the program does.
// warning: no qput sends Stop, so qget<Stop> receives nothing (§11.2)
thread_fn parked() {
    let s = qget<Stop>();
    print("parked: ", s.n);
}

export fn bump() -> i64 {
    calls += 1;
    seen.push(calls);
    zeros[999] += calls;
    sevens[999] += calls;
    qput(Note { n: calls });    // left in the queue, for goose_exit to free
    return calls;
}

export fn park() {
    thread_spawn(parked);
}

fn total(a: i64[:]) -> i64 {
    var sum = 0;
    for x in a { sum += x; }
    return sum;
}

fn main() {
    print("main: calls ", calls, " seen ", seen.len, " zeros ", total(zeros[..]), " sevens ",
          total(sevens[..]));
}
