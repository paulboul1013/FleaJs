function add(x){return y => x + y * 2;}
if (add(3)(4) !== 11) throw "closure";
if (hoisted() !== 4) throw "hoisting";
function hoisted() { var n = 4; var n; return n; }
let seen = 0;
for (var key in {a:1,b:2}) seen++;
for (let i=0;i<5;i++) {
  if (i===1) continue;
  if (i===4) break;
  seen += i;
}
if (seen !== 7) throw "loop control";
let obj = {n:3, inc(){return this.n++;}};
if (obj.inc() !== 3 || obj.n !== 4) throw "method receiver";
try { throw 42; } catch (err) { if (err !== 42) throw "catch"; }
let captures = [];
for (let i=0, j=4; i<3; i++) {
  captures[i] = () => i + j;
  j++;
  if (i===1) continue;
}
if (captures[0]()!==5 || captures[1]()!==7 || captures[2]()!==9)
  throw "loop closures";
let keys = {};
for (const k in {a:1,b:2}) {
  keys[k] = () => k;
  if (k==="a") continue;
  break;
}
if (keys.a()!=="a" || keys.b()!=="b" || typeof k!=="undefined")
  throw "for-in bindings";
let values = [3,4], readers = [];
for (const value of values) {
  readers.push(() => value);
  if (value===3) values.push(5);
}
if (readers[0]()!==3 || readers[1]()!==4 || readers[2]()!==5)
  throw "for-of bindings";
let outer = 10;
for (let i=0; i<3; i++) {
  if (i===0) { continue; }
  let outer = i;
  if (i===2) { break; }
}
if (outer!==10) throw "block exit";

if ((true ? (outer) : x => x) !== 10) throw "conditional arrow";
