// find on bytes goes by find_pair where the text is long enough, and by a plain
// loop on a short text and once find_pair has stopped too often in vain. Each
// has to find what a loop over every position finds: random texts of two to
// four letters, where stops in vain are common, and of all bytes; of every
// length around the one the search changes at; with words of 0 to 9 bytes,
// most of them taken from the text; at every start of the text in its array,
// so that a match just past the end of the slice is not taken for one.
import std;

fn slow(xs: u8[:], sub: u8[:]) -> i64 {
    for i in xs.len - sub.len + 1 {
        var same = true;
        for j in sub.len { if xs[i + j] != sub[j] { same = false; } }
        if same { return i; }
    }
    return -1;
}

fn random_texts() {
    var r = rng { 3 };
    var searches = 0;
    var found = 0;
    var wrong = 0;
    var text: u8[>..] = [];
    var word: u8[>..] = [];
    for round in 12000 {
        let letters = [2, 3, 4, 256][round & 3];
        text.clear();
        for i in r.rand_int(300) { text.push(('a' + r.rand_int(letters)) as! u8); }
        let from = r.rand_int(min(text.len, 40) + 1);
        let to = from + r.rand_int(text.len - from + 1);
        word.clear();
        let len = r.rand_int(10);
        if r.rand_int(4) > 0 && len <= text.len {
            let start = r.rand_int(text.len - len + 1);
            word.append(text[start..start + len]);
        } else {
            for i in len { word.push(('a' + r.rand_int(letters)) as! u8); }
        }
        let want = slow(text[from..to], word[..]);
        searches += 1;
        if want >= 0 { found += 1; }
        if find(text[from..to], word[..]) != want { wrong += 1; }
    }
    print(searches, " searches, ", found, " found, ", wrong, " wrong");
}

// The word at every place of a text of each length, and cut off by its end.
fn every_place(word: u8[:], fill: u8) {
    var wrong = 0;
    var text: u8[>..] = [];
    for len in 130 {
        for start in len + 1 {
            text.clear();
            for i in len { text.push(fill); }
            for c, j in word { if start + j < len { text[start + j] = c; } }
            if find(text[..], word) != slow(text[..], word) { wrong += 1; }
        }
    }
    print(word, ": ", wrong, " wrong");
}

fn main() {
    random_texts();
    every_place("needle", 'x');
    every_place("needle", 'n');
    every_place("aba", 'a');
    every_place("ab", 'a');
    every_place("q", 'x');

    // Stops in vain at every position, then the word.
    var text: u8[>..] = [];
    for i in 5000 { text.push('a'); }
    text.append("aabaa");
    print(find(text, "aabaa"), " ", find(text, "aacaa"), " ", find(text, ""));   // 5000 -1 0
    // Other elements, and an array beside a slice.
    let numbers = [3, 1, 4, 1, 5];
    print(find(numbers, [1, 5]), " ", find(numbers[..], [4, 4]), " ", find(text, [97, 98]));   // 3 -1 5001
}
