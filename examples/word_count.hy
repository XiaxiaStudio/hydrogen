fn main() {
    let text = "the quick brown fox jumps over the lazy dog the fox"
    var counts: Map<String, Int> = Map {}
    for word in text.split(" ") {
        let current = counts.get(word).unwrap_or(0)
        counts.insert(word, current + 1)
    }
    var words = counts.keys()
    words.sort()
    for w in words {
        println("{}: {}", w, counts[w])
    }
}
