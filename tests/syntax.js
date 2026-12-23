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
