var parsed = JSON.parse('{"a":[1.25e2,true,null,"\\u00e9\\n"],"a2":false}');
if (parsed.a[0] !== 125 || parsed.a[3] !== "é\n") throw "parse";
if (JSON.stringify(parsed) !== '{"a":[125,true,null,"é\\n"],"a2":false}') throw "roundtrip";
if (JSON.stringify([undefined, {x:undefined}]) !== '[null,{}]') throw "undefined";
var invalid = false;
try { JSON.parse('[01]'); } catch (e) { invalid = true; }
if (!invalid) throw "invalid JSON accepted";
var urlRe = /^([A-Za-z][A-Za-z0-9+.-]*:)(?:\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/;
var parts = urlRe.exec("https://example.org/path?q=1#x");
if (parts[1] !== "https:" || parts[2] !== "example.org" || parts[3] !== "/path" || parts[4] !== "?q=1" || parts[5] !== "#x") throw "URL";
parts = urlRe.exec("mailto:name");
if (parts[2] !== undefined || parts[3] !== "name") throw "optional";
if (JSON.stringify("a \tb\nc".split(/[\t\n\f\r ]+/)) !== '["a","b","c"]') throw "split";
if (!/^(abc|foo)\d+$/i.test("FOO23") || /a+b/.test("aaac")) throw "test";
var word = new RegExp("\\w+", "g");
if (word.exec("a bb")[0] !== "a" || word.exec("a bb").index !== 2 || word.test("a bb")) throw "global";
if (!(JSON.parse('"a\\u0000b"') < JSON.parse('"a\\u0000c"'))) throw "embedded NUL";
if (!/\bx/.test("x") || !/\bfoo\b/.test("a foo.") || /\bfoo\b/.test("afoo foo_ 1foo")) throw "word boundary";
if (/\b/.test("") || /\b/.test(" -") || /\bx/.exec("ax x").index !== 3) throw "boundary position";
if (!/a\Bb/.test("ab") || /\Bx/.test("x") || !/\B/.test("")) throw "non-boundary";
if (!/[\b]/.test("\b") || /[\b]/.test("b")) throw "backspace class";
if ("ab, c".split(/\b/).join("|") !== "ab|, |c" || !/^(\bfoo|bar)\b$/i.test("FOO")) throw "boundary split";
if (JSON.stringify({b:1, 10:2, a:3, 9:4}) !== '{"9":4,"10":2,"b":1,"a":3}') throw "key order";
if (JSON.stringify(JSON.parse('{"z":1,"2":{"y":1,"1":2}}')) !== '{"2":{"1":2,"y":1},"z":1}') throw "nested key order";
// The keys are settled before the first getter runs.
let shifting = {};
Object.defineProperty(shifting, "first", {enumerable:true, configurable:true, get:function() {
  delete shifting.gone; delete shifting.first; shifting.late = 1; shifting[0] = 1;
  for (let i = 0; i < 9; i++) shifting["more" + String(i)] = i;
  return "x";
}});
shifting.gone = 1; shifting.last = 2;
if (JSON.stringify(shifting) !== '{"first":"x","last":2}') throw "changing keys";
// Each row is an expression that has to be true.
function all(name, rows) { for (var i = 0; i < rows.length; i++) if (rows[i] !== true) throw name + " " + String(i); }
function found(re, text) { var m = re.exec(text); return m ? String(m.index) + ":" + m.map(String).join("|") : "none"; }
// Positions and the dot count UTF-16 units, not bytes.
all("units", [
  found(/^.$/, "中") === "0:中", found(/b/, "é中b") === "2:b", found(/^..$/, "😀") === "0:😀", !/^.$/.test("😀"),
  found(/[中-文]+/, "a中文b") === "1:中文", found(/[^a]/, "é") === "0:é", !/[中]/.test("丮"), !/[é]/.test("è"),
  found(/\ude00/, "😀") === "1:\ude00", "é中".split(/(?:)/).join("|") === "é|中", "a中b中".split(/中/, 2).join("|") === "a|b"
]);
var every = /中/g, places = [], hit;
while ((hit = every.exec("a中中b中"))) places.push(String(hit.index) + "-" + String(every.lastIndex));
all("lastIndex", [places.join() === "1-2,2-3,4-5", every.lastIndex === 0]);
all("escapes", [
  /^\u0041\x42\cJ\0$/.test("AB\n\0"), /^[\u4e00-\u9fff]$/.test("中"), !/^[\u4e00-\u9fff]$/.test("a"), /^\u4e$/.test("u4e"),
  /^\s+$/.test(" \u3000\u00a0\ufeff\u2028"), !/\S/.test("\u3000"), /^\W$/.test("中"), !/./.test("\n\r\u2028\u2029"),
  /^b$/m.test("a\u2028b"), /[^]/.test("\n"), !/[]/.test("a"), /./s.test("\u2028")
]);
all("ignoring case", [
  /É/i.test("é"), /[à-ý]/i.test("Ä"), !/[à-ý]/.test("Ä"), !/[^é]/i.test("É"), /σ/i.test("ς"), /ÿ/i.test("Ÿ"), /ж/i.test("Ж"),
  !/ß/i.test("SS"), !/s/i.test("ſ"), !/\w/i.test("ſ"), !/[a-z]/i.test("\u212a")
]);
// A loop forgets what the turn before captured, and no turn may be empty.
all("loops", [
  found(/(z)((a+)?(b+)?(c))*/, "zaacbbbcac") === "0:zaacbbbcac|z|ac|a|undefined|c", found(/(a*)*/, "b") === "0:|undefined",
  found(/()?/, "b") === "0:|undefined", found(/(?:|a)+/, "a") === "0:a", found(/(?:a*|b)*c/, "aabbc") === "0:aabbc"
]);
var copy = new RegExp(/a\/b/g), slash = new RegExp("/[/]\n");
all("properties", [
  String(copy) === "/a\\/b/g", copy.global && !copy.ignoreCase && copy.flags === "g", RegExp("a", "mig").flags === "gim",
  slash.source === "\\/[/]\\n" && slash.test("//\n"), new RegExp("").source === "(?:)", copy instanceof RegExp,
  Object.keys(copy).length === 0, copy.exec === slash.exec, Object.keys(/a/.exec("a")).join() === "0,index,input,groups"
]);
var tree = {a: 1, b: [1, {c: 2}], e: {}, f: []}, gave = [];
function record(key, value) { gave.push(typeof key + key + ":" + (this === tree ? "tree" : typeof this)); return value; }
all("indent", [
  JSON.stringify(tree, null, 2) === '{\n  "a": 1,\n  "b": [\n    1,\n    {\n      "c": 2\n    }\n  ],\n  "e": {},\n  "f": []\n}',
  JSON.stringify([1], null, "--") === "[\n--1\n]", JSON.stringify([1], null, 99) === "[\n          1\n]",
  JSON.stringify([1], null, "中中中中中中中中中中中") === "[\n中中中中中中中中中中1\n]", JSON.stringify([1], null, 0) === "[1]",
  JSON.stringify([1], null, new Number(1)) === "[\n 1\n]"
]);
all("replacer", [
  JSON.stringify(tree, ["c", "b", "b"]) === '{"b":[1,{"c":2}]}', JSON.stringify({1: 1, a: 2}, [1]) === '{"1":1}',
  JSON.stringify(tree, function (key, value) { return key === "b" ? undefined : typeof value === "number" ? value + 1 : value; }) === '{"a":2,"e":{},"f":[]}',
  JSON.stringify(1, function () { return [undefined, function () {}].length ? undefined : 1; }) === undefined,
  JSON.stringify({b: tree.b}, record) === '{"b":[1,{"c":2}]}',
  gave.join() === "string:object,stringb:object,string0:object,string1:object,stringc:object"
]);
all("values", [
  JSON.stringify({a: {toJSON: function (key) { return key + this.x; }, x: "y"}}) === '{"a":"ay"}',
  JSON.stringify([new Number(3), new String("s"), new Boolean(false)]) === '[3,"s",false]',
  JSON.stringify("a\ud800\udc00\ud800") === '"a\ud800\udc00\\ud800"', JSON.parse('"\\ud83d\\ude00"') === "😀",
  JSON.parse('"\\ud800x"') === "\ud800x", JSON.stringify("\0\x1f\x7f") === '"\\u0000\\u001f\x7f"'
]);
all("reviver", [
  JSON.stringify(JSON.parse('{"a":[1,2,{"b":3}],"c":4}', function (key, value) { return key === "c" ? undefined : typeof value === "number" ? value * 2 : value; })) === '{"a":[2,4,{"b":6}]}',
  JSON.parse('[1,2]', function (key, value) { return key === "" ? value.length + this[""].length : value; }) === 4,
  JSON.parse('{"a":1}', 5).a === 1, !(1 in JSON.parse('[1,2]', function (key, value) { return key === "1" ? undefined : value; }))
]);
