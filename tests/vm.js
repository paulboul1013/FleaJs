function check(ok) { if (!ok) throw new Error("assertion failed"); }
let errors = 0;
try { "1"-1; } catch(e) { if(e instanceof TypeError) errors++; }
try { "1"+1; } catch(e) { if(e.name === "TypeError") errors++; }
try { "1"<1; } catch(e) { errors++; }
check(errors === 3 && !(1=="1") && "a"+"b" === "ab");
check(("" || 3) === 3 && Number("1")-1 === 0);
function make(n) { return () => ++n; }
let next = make(7);
check(next() === 8 && next() === 9);
function Point(x) { this.x=x; }
Point.prototype.move=function(y){this.x+=y;};
let p=new Point(3); p.move(4); check(p.x===7);
check(performance.now() <= performance.now());
check((function(){let x = 1; {let x = 2;} return x;})() === 1);
check((function(){try {const x=2; x=3;} catch (e) {return e instanceof TypeError;}})());
let captured;
{ let secret=42; function readSecret(){return secret;} captured=readSecret; }
check(captured()===42);
let named=function recur(){ return () => recur; };
check(named()()===named);
function original(){return original;}
let alias=original;
original=17;
check(alias()===17);
let arrow=()=>2, rejected=false;
try { new arrow(); } catch(e) { rejected=e instanceof TypeError; }
check(rejected);
let keys={a:1}; keys["a\0b"]=2;
check(keys.a===1 && keys["a\0b"]===2 && Object.keys(keys)[1]==="a\0b");
check(JSON.parse(JSON.stringify(keys))["a\0b"]===2);
check(JSON.stringify([1.0000000000000002,9007199254740991])==="[1.0000000000000002,9007199254740991]");
