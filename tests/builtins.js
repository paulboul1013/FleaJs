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
console.log("builtins ok");
