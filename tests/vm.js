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
check(7%4===3 && -7%4===-3 && 2**3**2===512 && 1/-0===-Infinity && 5-7===-2);
check((6&3)===2 && (6|3)===7 && (6^3)===5 && ~5===-6 && +5===5 && -(-5)===5);
check((1<<31)===-2147483648 && (-9>>1)===-5 && (-1>>>0)===4294967295 && (1<<33)===2);
check((4294967297.5|0)===1 && (-2147483649|0)===2147483647 && (NaN|0)===0 && (1e300|0)===0);
check(!(NaN===NaN) && NaN!==NaN && !(NaN<1) && !(NaN>=1) && 0===-0);
check(1<2 && !(2<2) && 2<=2 && 3>2 && !(2>2) && 2>=2 && 1!=2 && 2==2);
check("a"<"b" && "b">"a" && "a"<="a" && "b">="a" && "ab"==="a"+"b" && "ab"!=="ac");
check("a" in {a:1} && !("b" in {a:1}) && typeof void 0==="undefined" && !0);
let folded=1; folded+=5; folded-=2; folded*=9; folded/=3; folded%=7; folded**=3;
check(folded===125);
folded<<=4; folded>>=1; folded>>>=1; folded&=508; folded|=3; folded^=1;
check(folded===502);
let operatorErrors=[];
for (const bad of [()=>1+"1", ()=>"1"*1, ()=>1<"2", ()=>null|0, ()=>-"1", ()=>~true])
  try { bad(); } catch(e) { operatorErrors.push(e.message.split(": ")[1]); }
check(operatorErrors.join("|")==="cannot apply + to number and string|cannot apply * to string and number|cannot apply < to number and string|cannot apply | to object and number|- expects a number, got string|~ expects a number, got boolean");
