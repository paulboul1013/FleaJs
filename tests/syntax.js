let checks = 0;
function same(actual, expected) {
  checks++;
  if (actual !== expected) throw new Error("check " + String(checks) + ": got " + String(actual) + ", expected " + String(expected));
}
let log = [];
function note(x) { log.push(x); return x; }
function noted() { const text = log.join(); log = []; return text; }

// Templates turn each part into text, from left to right.
let who = "Bo";
same(`hi ${who}, ${1 + 1}${[1, 2]} ${null}`, "hi Bo, 21,2 null");
same(`a${`b${`c`}d`}e` + `${"}"}` + `\`\${x}$ $$ {}`, "abcde}`${x}$ $$ {}");
same(`line
two`, "line\ntwo");
same(`${{toString() { note("text"); return "t"; }, valueOf() { note("value"); return 1; }}}${note("after")}`, "tafter");
same(noted(), "text,after");
same("\u{1F600}" + "\u{41}", "\ud83d\ude00A");
same([1_000, 0xff_ff, 0b1_0, 1_0.5_5, 1_0e-1_0].join(), "1000,65535,2,10.55,1e-9");

// ?? only replaces null and undefined, and ?. gives up on the whole chain.
same([null ?? 1, undefined ?? 2, 0 ?? 3, "" ?? 4, (null || 0) ?? 5].join(), "1,2,0,,0");
let box = {a: null, b: 0, c: {d: {e() { return this === box.c.d; }}}};
same([box.a ??= 1, box.a ??= 2, box.b ||= 3, box.b &&= 4, box.none ??= 5].join(), "1,1,3,4,5");
let unnamed; unnamed ??= function() {};
same(unnamed.name, "unnamed");
same(1 ?? note("skipped"), 1);
same([box?.c?.d.e(), box.x?.y.z.w, box?.["c"]?.d?.e?.(), box.x?.(note("skipped")), (box?.c.d.e)()].join(), "true,,true,,true");
same(delete box?.c?.d && !("d" in box.c) && delete box.x?.y, true);
same(true?.5:1, .5);
same(noted(), "");

// switch compares strictly, falls through, and finds default last.
function pick(x) {
  const seen = [];
  switch (x) {
    default: seen.push("default");
    case 1: seen.push("one"); break;
    case "1": { seen.push("text"); break; }
    case note(2): case 3: let kept = "few"; seen.push(kept);
  }
  return seen.join("+");
}
same([pick(1), pick("1"), pick(3), pick(9)].join(), "one,text,few,default+one");
same(noted(), "2,2");
let odd = [];
for (let i = 0; i < 6; i++) switch (i % 3) { case 0: continue; case 1: odd.push(i); }
same(odd.join(), "1,4");

// Labels name a loop to go on with or any statement to leave.
outer: for (let i = 0; i < 4; i++) {
  for (const c of "ab") {
    if (i === 1) continue outer;
    if (i === 3) break outer;
    note(c + String(i));
  }
}
same(noted(), "a0,b0,a2,b2");
block: { note("in"); if (checks) break block; note("not here"); }
same(noted(), "in");

// finally runs on every way out, and has the last word.
function leave(how) {
  for (let i = 0; i < 3; i++) {
    try {
      try {
        if (how === "throw") throw how;
        if (how === "return") return how;
        if (how === "break") break;
        if (i < 2) continue;
      } catch (e) {
        note("caught");
        return e;
      } finally {
        note("inner" + String(i));
      }
    } finally {
      note("outer");
      if (how === "override") return "overridden";
    }
  }
  return "end";
}
same([leave("throw"), noted(), leave("return"), noted(), leave("break"), noted()].join(" "),
  "throw caught,inner0,outer return inner0,outer end inner0,outer");
same(leave("") + " " + noted(), "end inner0,outer,inner1,outer,inner2,outer");
same(leave("override"), "overridden");
let passed = "";
try { try { throw 1; } finally { passed += "f"; } } catch (e) { passed += String(e); }
same(passed, "f1");
same((() => { let x = 1; try { return x; } finally { x = 2; } })(), 1);
noted();

// Strings are walked by character, not by unit.
for (const c of "a\ud83d\ude00") note(c.length);
same(noted(), "1,2");

// Spread takes arrays, strings and arguments apart, objects field by field.
function count(...all) { return all.length; }
same([...[1, 2], ..."ab", 3, , ...[]].length, 6);
same([count(...[1, 2], 3, ..."xy"), count(...[]), Math.max(0, ...[4, 9], 5), new Array(...[7, 8]).join("+")].join(), "5,0,9,7+8");
let counter = {n: 1, add(...by) { return by.reduce((sum, x) => sum + x, this.n); }};
same(counter.add(...[2, 3]) + counter?.["add"](...[4]), 11);
let source = {get late() { note("read"); return 1; }, a: 2};
let copied = {a: 0, ...source, ...null, ..."h", b: 3};
same(Object.keys(copied).join() + String(copied.late + copied.late), "0,a,late,b2");
same(noted(), "read");

// Accessors in literals, beside fields that are only named get and set.
let range = {low: 1, get size() { return this.low * 2; }, set size(x) { this.low = x; }, get: "g", set(x) { return x; }, get ["k" + "1"]() { return "computed"; }};
range.size = 5;
same([range.size, range.low, range.get, range.set(4), range.k1, Object.keys(range).length].join(), "10,5,g,4,computed,5");
same({get x() { return 1; }, x: 2}.x, 2);

// Parameters: defaults only stand in for undefined and see those before them.
function area(w, h = w, {unit = "m", ...more} = {}, ...rest) { return [w * h, unit, Object.keys(more).join("+"), rest.length].join(":"); }
same([area(2), area(2, 3), area(2, undefined, {unit: "k", x: 1, y: 2}, 0, 0), area.length].join(), "4:m::0,6:m::0,4:k:x+y:2,1");
let grow = ([a, b] = [1, 2], c = () => a + b) => { var a = 10; return c() + a; };
same(grow() + grow([3, 4]), 30);
function later(a = who, b = () => who) { var who = "inner"; return a + b() + who; }
same(later(), "BoBoinner");
function again(a, keep = () => a) { var a; const before = a; a = 9; return String(before) + String(keep()); }
same(again(5), "55");

// Patterns in declarations, assignments, loops and catch.
let [one, , three = 3, ...tail] = [1, 2, undefined, 4, 5];
same([one, three, tail.length].join(), "1,3,2");
let {a: renamed, ["b" + "c"]: {d: [deep] = [6]}, absent = note("used"), ...others} = {a: 1, bc: {}, e: 2, f: 3};
same([renamed, deep, absent, Object.keys(others).join("+")].join() + noted(), "1,6,used,e+fused");
[one, three] = [three, one];
let place = {};
same(([place.x, place["y"], ...place.z] = "abcd"), "abcd");
same([one, three, place.x, place.y, place.z.join("")].join(), "3,1,a,b,cd");
({x: place.y, ...place.rest} = {x: 1, q: 2});
same(place.y + place.rest.q, 3);
let readers = [];
for (const [key, {n}] of [["p", {n: 1}], ["q", {n: 2}]]) readers.push(() => key + String(n));
for (const {} of [1, 2]) note("turn");
for (place.each of [7, 8]);
same(readers.map(f => f()).join() + noted() + String(place.each), "p1,q2turn,turn8");
try { throw {message: "m", at: [4, 2]}; } catch ({message, at: [line]}) { same(message + String(line), "m4"); }
let {anonymous = () => 1} = {};
same(anonymous.name, "anonymous");
var {length: size} = "four", [first] = [size];
same(first, 4);

// What cannot be taken apart, and what is not a pattern.
function failure(f) { try { f(); return "none"; } catch (e) { return e.name; } }
same([failure(() => { let {} = null; }), failure(() => { let [] = {}; }), failure(() => [...5]), failure(() => { (({a}) => a)(); }), failure(() => Math.max(...null))].join(), "TypeError,TypeError,TypeError,TypeError,TypeError");
same((who, [1, 2][1]) + ({a: (3)}).a, 5);
same([/[)(]/.test("("), 8 / 2 / (2), (() => { if (one) /[}"]/.test("}"); return [4][0] / 2; })()].join(), "true,2,2");

// Literals that hold patterns, or start like one, are still literals.
let inner, holder = {a: 1, f() { let q; [q] = [4]; return q; }, get g() { let q; ({q} = {q: 5}); return q; }, last: [inner] = [6]};
same([holder.f(), holder.g, inner, holder.last.length].join(), "4,5,6,1");
({get: inner, set: place.set = 2, f: (function() { return place; })().own} = {get: 1, f: 3});
same([inner, place.set, place.own].join(), "1,2,3");
let index = 3, instance = 4
same(index + instance, 7);

// A name belongs to its whole scope, and cannot be used before it is declared
// there, even if one outside has the same name.
let shade = "outer", early = [];
function tried(f) { try { early.push(f()); } catch (e) { early.push(e.name); } }
{
  tried(() => shade);
  tried(() => { shade = 1; });
  tried(() => shade++);
  tried(() => typeof shade);
  tried(() => { [shade] = [1]; });
  let shade = "inner";
  tried(() => shade);
}
same(`${early} ${shade}`, "ReferenceError,ReferenceError,ReferenceError,ReferenceError,ReferenceError,inner outer");
early = [];
tried(() => { let shade = shade; });
tried(() => { const [a = shade, shade] = []; });
tried(() => { for (const shade of shade) ; });
tried(() => { switch (1) { case 0: let shade; case 1: return shade; } });
tried(() => ((a = shade, shade) => a)());
tried(() => { return later(); let shade; function later() { return shade; } });
tried(() => tardy);
for (const turn of [1, 2]) { tried(() => shade); let shade = turn; tried(() => shade); }
let tardy;
same(early.join(), "ReferenceError,ReferenceError,ReferenceError,ReferenceError,ReferenceError,ReferenceError,ReferenceError,ReferenceError,1,ReferenceError,2");
tried(() => tardy);
same(early.pop(), undefined);

// Parameters and patterns do not see what the block after them declares.
early = [];
(function (a = shade) { early.push(a); let shade = "body"; early.push(shade); })();
(({a = shade}, b = a) => { tried(() => shade); const shade = "body"; early.push(b + shade); })({});
(function (a = () => shade) { let shade = "body"; early.push(a() + shade); })();
try { throw []; } catch ([a = shade, b = () => shade]) { let shade = "caught"; early.push(a, b(), shade); }
same(early.join(), "outer,body,ReferenceError,outerbody,outerbody,outer,outer,caught");

// A function can be used in all of its block.
function whose() { return "outer"; }
early = [];
const turned = true;
for (const turn of [1, 2]) { early.push(whose()); function whose() { return turn; } }
switch (2) { case 1: function whose() { return "case"; } case 2: early.push(whose()); }
{ early.push(even(4)); function even(n) { return n ? odd(n - 1) : "even"; } function odd(n) { return n ? even(n - 1) : "odd"; } }
{ if (!turned) function whose() { return "branch"; } early.push(whose()); }
same(early.join(), "1,2,case,even,outer");

// The same name in another scope is another variable.
{ let shade = 1; { let shade = 2; { var within = shade; } } same(shade + within, 3); }
for (let i = 0; i < 1; i++) { let i = "body"; same(i, "body"); }
try { throw "thrown"; } catch (e) { var e; same(e, "thrown"); { let e = "block"; same(e, "block"); } }
(function f(g) { { let g = 1; } var g; function h() {} var h; let f = "own"; same(`${f} ${g} ${typeof h}`, "own 2 function"); })(2);

// An arrow function ends with its body, so what is on the next line is new.
let ended = () => { return "ended"; }
[1, 2].map(x => note(x))
let closed = x => { return x; }
(note(3))
same(ended() + closed("!") + noted(), "ended!1,2,3");

// A class makes objects that share its methods, which no loop comes across.
class Point {
  constructor(x, y = 2) { this.x = x; this.y = y; }
  sum() { return this.x + this.y; }
  get double() { return 2 * this.sum(); }
  set both(v) { this.x = this.y = v; }
  ["re" + "set"]() { this.both = 0; return this; }
  get() { return "get"; } static() { return "static"; } 0() { return "zero"; };
}
let point = new Point(1), found = [];
for (const key in point) found.push(key);
same([point.sum(), point.double, point.reset().sum(), point.get(), point.static(), point[0]()].join(), "3,6,0,get,static,zero");
same(`${found} ${Object.keys(Point.prototype)} ${typeof Point} ${Point.name} ${Point.length} ${point.sum.name} ${point.reset.name}`, "x,y  function Point 1 sum reset");
same(point instanceof Point && point.constructor === Point && !("prototype" in point.sum), true);
same(String(class { m() { return 1; } }) + String(point.sum), "class { m() { return 1; } }sum() { return this.x + this.y; }");
same(JSON.stringify([new (class { constructor() { return {own: 1}; } })(), new (class { constructor() { this.a = 1; return 5; } })()]), '[{"own":1},{"a":1}]');

// Only new can call one, and its code hears of every mistake.
function thrown(f) { try { return f(); } catch (e) { return e.name; } }
class Careful {
  get only() { return 1; }
  self() { return this; }
  inner() { return (function() { return this; })(); }
  write() { this.only = 2; }
  count() { this.only++; }
  leak() { leaked = 1; }
  drop() { delete Careful.prototype; }
  rename() { Careful = null; }
}
let careful = new Careful(), {self} = careful;
same([thrown(() => Careful()), thrown(() => Careful.call({})), thrown(() => new careful.self()), self(), careful.inner()].join(), "TypeError,TypeError,TypeError,,");
same([thrown(() => careful.write()), thrown(() => careful.count()), thrown(() => careful.leak()), thrown(() => careful.drop()), thrown(() => careful.rename()), typeof leaked].join(), "TypeError,TypeError,ReferenceError,TypeError,TypeError,undefined");

// Its name works like that of a let. Inside, it always means the class.
early = [];
{
  tried(() => new Shape());
  class Shape { me() { return Shape; } }
  const Same = Shape;
  Shape = null;
  same(new Same().me() === Same, true);
}
tried(() => Shape);
let Plain = class {}, Given = class Own { me() { return Own.name; } }, table = {Kept: class {}, ["Com" + "puted"]: class {}};
same([early, Plain.name, Given.name, new Given().me(), typeof Own, table.Kept.name, table.Computed.name, (class {}).name].join(), "ReferenceError,ReferenceError,Plain,Own,Own,undefined,Kept,Computed,");

// A class that extends another gets its methods, and can call those it
// replaces. Super reaches them from arrow functions and object literals too.
class Spot extends Point {
  constructor(x, color) { super(x, x); this.color = color; }
  sum() { return super.sum() + 1; }
  get double() { return `${super.double} ${(() => super["sum"]())()}`; }
  set both(v) { super.both = v + 1; }
  mark() { super.kind = "marked"; super.count ??= 1; return this.kind; }
}
let spot = new Spot(3, "red");
same([spot.sum(), spot.double, spot.color, spot.reset().sum(), spot.mark(), "kind" in Point.prototype].join(), "7,14 6,red,3,marked,false");
same(spot instanceof Point && spot instanceof Spot && Spot.__proto__ === Point && Spot.prototype.__proto__ === Point.prototype, true);
let speech = {__proto__: {say() { return `I am ${this.who}`; }}, who: "me", say() { return super.say() + "!"; }};
same(speech.say() + speech.say.call({who: "you"}), "I am me!I am you!");
class Heir extends Point {}
function Old(x) { this.old = x; }
Old.prototype.sum = () => "old";
class Renewed extends Old { sum() { return super.sum() + this.old; } }
same([new Heir(4, 5).sum(), Heir.length, new Heir(1).constructor.name, new Renewed("est").sum()].join(), "9,0,Heir,oldest");

// This exists once super has been called, wherever that is.
let kept;
class Late extends Point {
  constructor(when) {
    kept = () => this;
    if (when === "never") return;
    if (when === "other") return {other: true};
    if (when === "number") { super(); return 1; }
    if (when === "early") this.x = 1;
    const later = () => super(7);
    same(later() === this, true);
    if (when === "twice") super(8);
  }
}
same(["never", "number", "early", "twice"].map(when => thrown(() => new Late(when))).join(), "ReferenceError,TypeError,ReferenceError,ReferenceError");
same([new Late("other").other, new Late().x, kept().x].join(), "true,7,7");
same([5, undefined, () => 1, speech.say].map(base => thrown(() => class extends base {})).join(), "TypeError,TypeError,TypeError,TypeError");
class Bare extends null { constructor() { return Object.create(Bare.prototype); } }
same(typeof new Bare().toString, "undefined");

// It can extend what is built in.
class Missing extends TypeError {
  constructor(what) { super(`no ${what}`); this.what = what; }
  get name() { return "Missing"; }
}
try { throw new Missing("key"); } catch (e) {
  same([e, e.what, e instanceof Missing, e instanceof TypeError, e instanceof Error].join(), "Missing: no key,key,true,true,true");
}
class Stack extends Array { top() { return this[this.length - 1]; } }
let stack = new Stack();
stack.push(1, 2, 3);
same([stack.top(), stack.length, Array.isArray(stack), stack instanceof Stack, stack].join(), "3,3,true,true,1,2,3");
class Loud extends String { shout() { return this.toUpperCase() + "!"; } }
class Copy extends Object { constructor(from) { super(from); } }
same([new Loud("hey").shout(), new Loud("hey").length, new Copy(spot) === spot, new Copy(spot) instanceof Copy].join(), "HEY!,3,false,true");

// Fields are set on each new object, in order, before the constructor runs or
// once super has returned. Their keys are found only once.
let made = 0, words = ["one", "two"];
class Counter {
  count = 0; step = this.count + 1
  id = ++made
  tick = () => { this.count += this.step; return this; }
  [note(words[0])] = note("value"); [note(words[1])]
  get = "get"; static = "static"; empty
  constructor(x = this.step) { this.start = x; }
}
same(noted(), "one,two");
let ticker = new Counter(), {tick} = ticker;
tick(); tick();
same([ticker.count, new Counter(5).id, ticker.start, tick.name, ticker.tick === new Counter().tick, noted()].join(), "2,2,1,tick,false,value,value,value");
same(Object.keys(ticker).join(), "count,step,id,tick,one,two,get,static,empty,start");
class Early {
  constructor() { this.seen = Object.keys(this).join(); }
  set replaced(v) { note("setter"); }
  shout() { return "early"; }
}
class Later extends Early {
  replaced = 1; said = super.shout(); again = () => super.shout(); Kind = class {};
  constructor() { super(); this.last = this.said; }
  shout() { return "later"; }
}
let fresh = new Later();
same([fresh.seen, fresh.replaced, fresh.last, fresh.again(), fresh.shout(), fresh.Kind.name, noted()].join(), ",1,early,early,later,Kind,");

// Static members belong to the class itself, and to those that extend it.
class Registry {
  static size = 0; static first = this.size + 1; static self = () => this
  static add(item) { this.size++; return super.toString === Function.prototype.toString && item; }
  static get full() { return this.size > 1; }
  static { var local = "block"; this.label = `${local} ${this.first}`; }
  static { this.label += "s"; for (const x of [1, 2]) if (x > 1) break; else this.last = x; }
  static [note("key")] = note("set"); static static = "static"; static;
  size = "own"
}
class Special extends Registry {
  static add(item) { return super.add(item) + "!"; }
  static name = "Renamed"; static twice = super.label + super.label;
}
same([Registry.add("a"), Special.add("b"), Registry.size, Special.size, Registry.full, Special.full].join(), "a,b!,1,2,false,true");
same([Registry.first, Registry.self() === Registry, Registry.label, Registry.last, Registry.static, Special.twice, typeof local, noted()].join(), "1,true,block 1s,1,static,block 1sblock 1s,undefined,key,set");
same([Special.name, new Special().size, Object.keys(new Registry()), Object.keys(Special), "add" in new Special()].join(), "Renamed,own,static,size,name,twice,size,false");
let Unnamed = class { static known = this.name; }, Method = class { static name() { return "method"; } };
same([Unnamed.known, Method.name()].join(), "Unnamed,method");
same(thrown(() => class { static ["proto" + "type"] = 1; }), "TypeError");

// Only the code of a class can use its private names. To everything else, what
// they hold is not there.
class Account {
  #balance = 0; #log = []; static #count = 0; name = "account"
  constructor() { this.#id = ++Account.#count; }
  #id;
  deposit(n) { this.#check(n); this.#balance += n; this.#log.push(n); return this; }
  #check(n) { if (n <= 0) throw new RangeError("bad amount"); }
  get #double() { return this.#balance * 2; }
  set #double(n) { this.#balance = n / 2; }
  twice() { this.#double++; return this.#double; }
  swap() { [this.#balance, this.#id] = [this.#id, this.#balance]; return `${this.#id} ${this.#balance}`; }
  all() { let s = ""; for (const n of this.#log) s += `${n}${this.#log.length}`; return s; }
  static read(o) { return o.#balance; }
  static maybe(o) { return o?.#balance; }
  static owns(o) { return #balance in o && !(#balance in {}); }
  static get count() { return this.#count; }
  static spoil(o) { o.#check = 1; }
}
let account = new Account().deposit(5).deposit(7);
same([Account.read(account), account.twice(), account.swap(), account.all(), Account.count].join(), "12,25,12.5 1,5272,1");
same([Account.owns(account), Account.owns({}), Account.maybe(), thrown(() => account.deposit(0))].join(), "true,false,,RangeError");
same([Object.keys(account), JSON.stringify(account), "#balance" in account, account["#balance"], account.hasOwnProperty("#id")].join(), 'name,{"name":"account"},false,,false');
same([{}, 5, undefined, Object.create(account)].map(o => thrown(() => Account.read(o))).join(), "TypeError,TypeError,TypeError,TypeError");
same([() => Account.owns(5), () => Account.spoil(account), () => (class extends Account {}).count].map(thrown).join(), "TypeError,TypeError,TypeError");

// Each class has its own names, even one that comes from the same text.
let marked = Base => class extends Base { #mark = Base.name; static has(o) { return #mark in o; } mark() { return this.#mark; } };
let First = marked(Point), Second = marked(First), twice = new Second(1);
same([twice.mark(), First.prototype.mark.call(twice), First.has(twice), Second.has(new First(1))].join(), ",Point,true,false");
class Passing { constructor(o) { return o; } }
class Stamp extends Passing { #stamp = 1; static read(o) { return o.#stamp; } }
let stamped = {};
new Stamp(stamped);
same([Stamp.read(stamped), thrown(() => new Stamp(stamped)), Object.keys(stamped).length].join(), "1,TypeError,0");

// The text of a class is strict from "extends" on, and what it extends runs
// before the private names of the class exist.
let fixed = Object.defineProperty({}, "r", { value: 1 });
same([thrown(() => class { [undeclared = 1]() {} }), typeof undeclared].join(), "ReferenceError,undefined");
same([thrown(() => class { [(fixed.r = 2, "k")]() {} }), thrown(() => class { [(delete fixed.r, "k")] = 1; }), thrown(() => class extends (fixed.r = 2, Object) {})].join(), "TypeError,TypeError,TypeError");
class Around {
  #x = "outer";
  make() { let read; class Within extends (read = o => o.#x, Object) { #x = "inner"; x() { return this.#x; } } return [read(this), new Within().x(), thrown(() => read(new Within()))].join(); }
}
same(new Around().make(), "outer,inner,TypeError");
class Rootless extends null { static set() { super.x = 1; return Rootless.x; } set() { super.x = 1; } get() { return super.x; } }
same([Rootless.set(), thrown(() => Rootless.prototype.set()), thrown(() => Rootless.prototype.get())].join(), "1,TypeError,TypeError");

// A class without a name of its own has the one it gets when its static members
// run.
let part = "by", keyed = { [part + "Key"]: class { static seen = this.name; } };
class Holder { static [part] = class { static seen = this.name; }; [part + "2"] = class { static seen = this.name; }; }
same([keyed.byKey.seen, Holder.by.seen, new Holder().by2.seen].join(), "byKey,by,by2");

// Every super() makes an object, also after one that failed.
class Fussy { #once = 1; constructor(fail) { if (fail) { this.left = 1; throw fail; } } static read(o) { return o.#once; } }
class Stubborn extends Fussy { constructor() { try { super("no"); } catch (e) { } super(); } }
same([Fussy.read(new Stubborn()), Object.keys(new Stubborn()).length].join(), "1,0");
// Built-ins that new did not call leave this alone.
class Text extends String { set() { this.make = String; return this.make("other"); } }
let text = new Text("me"), below = Object.create(Object.create(String.prototype));
String.call(below, "abc");
same([text.set(), text.toString(), text.length, below.length].join(), "other,me,2,0");
same([thrown(() => new (class extends Array { length = 2; })()), thrown(() => new (class extends String { 0 = 1; })("ab")), new (class extends Array { size = 2; })().size].join(), "TypeError,TypeError,2");

// After the body of an arrow function, a new line starts a statement.
let arrowBody = () => { }
+1
let arrowOne = () => { return 1; }
/x/.test("x")
same([typeof arrowBody, arrowOne(), (() => { }) ? 1 : 2].join(), "function,1,1");
