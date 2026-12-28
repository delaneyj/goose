// A global whose value is all zero bytes gets no initializer, since its
// storage starts as zeros (ZeroBytes): numbers, false, null references, and
// arrays and structs of them, nested, filled, listed or defaulted, and a
// limited array without elements. Whatever is not all zero bytes keeps its
// initializer: -0.0, which equals 0.0, the null of an optional index (§3.11),
// which is its integer's highest value, a limited array of zeros, which has a
// length, and a declared default. run_tests.py's zero_globals task reads in
// the C which of them are written at the start: those named keep_, and none
// named zero_.

struct Cell { a: i32, b: f64, on: bool }
struct Board { cells: Cell[3], rows: i64[2][4], mark: Cell&? }
struct Tile { n: i64 = 0, on: bool = false }
struct Level { n: i64, hp: i32 = 100 }
struct Step { at: u8 in? COLORS, n: i64 }
const COLORS: i32[3] = [10, 20, 30];

var zero_int:    i64 = 0;
var zero_byte:   u8  = 0;
var zero_float:  f64 = 0.0;
var zero_single: f32 = 0.0;
var zero_bool = false;
var zero_ref:    Cell&?      = null;
var zero_fill:   i64[300]    = [0; 300];
var zero_listed: f64[3]      = [0.0, 0.0, 0.0];
var zero_nested: i32[4][300] = [[0; 4]; 300];
var zero_struct = Cell { a: 0, b: 0.0, on: false };
var zero_cells: Cell[300] = [Cell { a: 0, b: 0.0, on: false }; 300];
var zero_board = Board { cells: [Cell { a: 0, b: 0.0, on: false }; 3], rows: [[0; 2]; 4] };
var zero_default: Cell;
var zero_tiles:   Tile[300]  = [Tile {}; 300];
var zero_limited: i64[..300] = [];

// Zeros as well, but a fill whose element leaves fields to their types'
// defaults is written all the same.
var defaults: Cell[300] = [Cell { .. }; 300];

var keep_float:  f64      = -0.0;
var keep_single: f32      = -0.0;
var keep_fill:   f64[300] = [-0.0; 300];
var keep_struct = Cell { a: 0, b: -0.0, on: false };
var keep_index:         u8 in? COLORS = null;
var keep_index_default: u8 in? COLORS;
var keep_indices:       (u8 in? COLORS)[300] = [null; 300];
var keep_step = Step { n: 0 };
var keep_limited: i64[..300] = [0, 0];
var keep_last:    i64[3]     = [0, 0, 1];
var keep_bool = true;
var keep_level: Level;

fn total(a: i64[:]) -> i64 {
    var sum = 0;
    for x in a { sum += x; }
    return sum;
}

fn main() {
    print(zero_int, " ", zero_byte, " ", zero_float, " ", zero_single, " ", zero_bool, " ",
          zero_ref == null);
    print(1.0 / zero_float, " ", 1.0 / zero_single, " ", 1.0 / zero_listed[2]);
    print(total(zero_fill[..]), " ", zero_listed, " ", zero_nested[299]);
    print(zero_struct, " ", zero_cells[299], " ", zero_default, " ", zero_tiles[299], " ",
          defaults[299]);
    print(zero_board.cells, " ", zero_board.rows, " ", zero_board.mark == null);
    print(zero_limited.len, " ", zero_limited);
    zero_limited.push(5);
    print(zero_limited.len, " ", zero_limited);

    print(1.0 / keep_float, " ", 1.0 / keep_single, " ", 1.0 / keep_fill[0], " ",
          1.0 / keep_fill[299], " ", 1.0 / keep_struct.b);
    print(keep_index, " ", keep_index_default, " ", keep_indices[0], " ", keep_indices[299], " ",
          keep_step);
    print(keep_limited.len, " ", keep_limited, " ", keep_last, " ", keep_bool, " ", keep_level);
}
