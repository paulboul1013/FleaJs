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
Object.defineProperty(shifting, "first", {enumerable:true, get:function() {
  delete shifting.gone; delete shifting.first; shifting.late = 1; shifting[0] = 1;
  for (let i = 0; i < 9; i++) shifting["more" + String(i)] = i;
  return "x";
}});
shifting.gone = 1; shifting.last = 2;
if (JSON.stringify(shifting) !== '{"first":"x","last":2}') throw "changing keys";
