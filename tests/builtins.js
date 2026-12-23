function check(ok, message) {
    if (!ok) throw Error(message);
}
var parentObject = {};
Object.defineProperty(parentObject, "label", {
    get: function () { return this.name.toUpperCase(); },
    set: function (value) { this.name = value; }
});
var childObject = Object.create(parentObject);
childObject.label = "tai";
check(childObject.label === "TAI" && Object.keys(childObject).join() === "name", "accessors");
function labels() {
    return Array.prototype.map.call(arguments, String).filter(function (s) {
        return s.indexOf("a") >= 0;
    });
}
check(labels.apply(null, ["ab", 2, "cat"]).join("/") === "ab/cat", "array callbacks");
check("a b  c".split(/ +/).slice(1).join("-") === "b-c", "regex split");
check("a::b::".split("::").length === 3, "empty field");
check("test:42".slice("test:42".lastIndexOf(":") + 1) === "42", "port");
check(String(TypeError("oops")) === "TypeError: oops", "error");
check(Math.floor(Number("2.75")) === 2 && !Boolean(0), "conversions");
var caughtCallback = false;
try {
    [1, 2].forEach(function (item) {
        if (item === 1) throw Error("stop");
        throw Error("unexpected extra call");
    });
} catch (err) {
    caughtCallback = err.message === "stop";
}
check(caughtCallback, "callback exception");
var items = [];
check(items.push(1, 2, 3) === 3 && items.pop() === 3, "array length");
check(items.reduce(function (total, value) { return total + value; }, 0) === 3, "reduce");
var mixed = "é😀中";
check(mixed.length === 4 && mixed[0] === "é" && mixed[3] === "中" && mixed[4] === undefined && mixed.slice(1, -1) === "😀" && mixed[1].length === 1 && mixed[1] + mixed[2] === "😀", "UTF-16 positions");
check(mixed.indexOf("中") === 3 && mixed.indexOf(mixed[2]) === 2 && mixed.lastIndexOf("😀", 1) === 1 && mixed.lastIndexOf("") === 4, "UTF-16 search");
var pieces = mixed.split("");
check(pieces.length === 4 && pieces[1] === mixed[1] && pieces.join("") === mixed, "UTF-16 split");
check("😀" < "Ａ" && "a\0b" > "a\0a" && "a\0" > "a", "UTF-16 ordering");
// Each row is a value followed by the text or value it has to equal.
function same(rows) {
    rows.forEach(function (row, i) {
        check(row[0] === row[1] && (row[0] !== 0 || 1 / row[0] === 1 / row[1]) ||
              row[0] !== row[0] && row[1] !== row[1],
              "row " + String(i) + ": " + String(row[0]) + ", not " + String(row[1]));
    });
}
same([
    [String(1e-7), "1e-7"], [String(0.000001), "0.000001"], [String(1.5e-10), "1.5e-10"],
    [String(5e-324), "5e-324"], [String(1.7976931348623157e308), "1.7976931348623157e+308"],
    [String(1e21), "1e+21"], [String(123456789012345680000), "123456789012345680000"],
    [String(1 / 3), "0.3333333333333333"], [String(0.1 + 0.2), "0.30000000000000004"],
    [String(2 ** -44), "5.684341886080802e-14"], [String(-1234.5), "-1234.5"],
    [(255).toString(16), "ff"], [(-255).toString(2), "-11111111"], [(0.5).toString(2), "0.1"],
    [(0.1).toString(3), "0.0022002200220022002200220022002201"], [(35).toString(36), "z"],
    [(2 ** 70).toString(16), "400000000000000000"], [(1.75).toString(undefined), "1.75"],
    [(0.9999999999999999).toString(3), "0.222222222222222222222222222222222"],
    [NaN.toString(2), "NaN"], [Infinity.toString(16), "Infinity"], [(-0).toString(2), "0"]
]);
same([
    [Number("0b101"), 5], [Number("0O17"), 15], [Number(" 0x1F\n"), 31], [Number("-0x1F"), NaN],
    [Number("0b2"), NaN], [Number("0x"), NaN], [Number("0x1p3"), NaN], [Number("0x1.8"), NaN],
    [Number("0x20000000000001"), 9007199254740992], [Number("0x20000000000003"), 9007199254740996],
    [Number("inf"), NaN], [Number("nan"), NaN], [Number("-Infinity"), -Infinity], [Number("+.5e1"), 5],
    [Number("\u3000\ufeff12\u00a0"), 12], [Number("\u180e1"), NaN], [Number("1e"), NaN], [Number(""), 0],
    [Number("-0"), -0], [Number("+"), NaN], [Number("1\0"), NaN],
    [parseInt("\u300042px"), 42], [parseInt("-0x1f"), -31], [parseInt("0b1"), 0], [parseInt("z", 36), 35],
    [parseInt("10", 4294967298), 2], [parseInt("10", 1), NaN], [parseInt("-0"), -0],
    [parseInt("123456789012345678901234567890"), 1.2345678901234568e29],
    [0b101 + 0o17, 20], [Object.keys({0x10: 1, 1.50: 2, 1e3: 3}).join(), "16,1000,1.5"]
]);
same([
    [Math.pow(1, NaN), NaN], [(-1) ** Infinity, NaN], [Math.round(-0), -0], [Math.round(-0.2), -0],
    [Math.round(0.49999999999999994), 0], [Math.round(-2.5), -2], [Math.round(2.5), 3],
    [Math.max(-0, 0), 0], [Math.min(0, -0), -0], [Math.max(), -Infinity], [Math.min(1, NaN), NaN]
]);
same([
    ["Straße ﬁ é".toUpperCase(), "STRASSE FI É"], ["ÉÀ İ".toLowerCase(), "éà i̇"], ["ǆ".toUpperCase(), "Ǆ"],
    ["ΟΔΟΣ ΣΑΣ. Σ".toLowerCase(), "οδος σας. σ"], ["𐐨".toUpperCase(), "𐐀"], ["中A😀".toLowerCase(), "中a😀"],
    ["\u3000\ufeff\u2028a b\u00a0\u2003".trim(), "a b"], ["\u200ba\u200b".trim().length, 3], ["\u3000".trim(), ""],
    ["a,b,c".split(",", 2).join("|"), "a|b"], ["abc".split("", 2).join("|"), "a|b"], ["a".split(",", 0).length, 0],
    ["a1b2c".split(/\d/, 2).join("|"), "a|b"], ["a1b2".split(/(\d)/, 2).join("|"), "a|1"],
    ["a,b".split(",", -1).length, 2], ["a,b".split(undefined, 0).length, 0]
]);
// Halves of a character that meet become that character, however they meet.
same([
    ["\ud83d\ude00", "😀"], ["\ud83d" + "\ude00", "😀"], [["\ud83d", "\ude00"].join(""), "😀"],
    [Object.keys({["\ud83d" + "\ude00"]: 1})[0], "😀"], [{"😀": 5}["\ud83d\ude00"], 5]
]);
console.log("builtins ok");
