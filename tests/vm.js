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
// One text is one property, however the key was made.
let box={name:1, 5:"five", "x y":2, "":3};
let na="na", joined=na+"me";
check(box[joined]===1 && box["name"]===1 && joined in box && box.hasOwnProperty(joined));
check(box[5]==="five" && box["5"]==="five" && box[2+3]==="five" && "5" in box && 5 in box);
check(box["05"]===undefined && box["5.0"]===undefined && box[" 5"]===undefined);
check(box["x"+" y"]===2 && box[""]===3 && box.absent===undefined && !("absent" in box));
box[-1]="minus"; box[1.5]="half"; box[-0]="zero"; box[1e21]="big";
check(box["-1"]==="minus" && box["1.5"]==="half" && box["0"]==="zero" && box["1e+21"]==="big");
box[4294967294]="last index"; box[4294967295]="a name";
check(box["4294967294"]==="last index" && box["4294967295"]==="a name");
check(delete box[joined] && !("name" in box) && delete box["5"] && box[5]===undefined);
box.name=4;
check(box.name===4 && JSON.parse("{\"name\":7,\"5\":8}")[joined]===7);
let edge=[]; edge[4294967295]=1; check(edge.length===0);
edge["3"]=1; check(edge.length===4 && Object.keys(edge).join()==="3,4294967295");
edge.length=2; check(edge.length===2 && Object.keys(edge).join()==="4294967295");
// Indices come first, ascending, then names in the order they were added.
let mixed={b:1, 10:1, a:1, 9:1, "01":1, 4294967294:1, "-1":1, 0:1}, order=[];
for (const k in mixed) order.push(typeof k+k);
check(order.join()==="string0,string9,string10,string4294967294,stringb,stringa,string01,string-1");
check(Object.keys(mixed).join()==="0,9,10,4294967294,b,a,01,-1");
delete mixed.b; delete mixed[9]; mixed.b=2; mixed.a=2; mixed[9]=2;
check(Object.keys(mixed).join()==="0,9,10,4294967294,a,01,-1,b");
let sparse=[]; sparse[3]=1; sparse.x=1; sparse[1]=1;
check(Object.keys(sparse).join()==="1,3,x");
// Every way of adding an element moves the length.
let grown=[1,2,3];
Object.defineProperty(grown, 5, {value:6, enumerable:true, configurable:true});
check(grown.length===6 && grown.push(7)===7 && grown[6]===7 && grown[5]===6);
Object.defineProperty(grown, "8", {get:function(){return 9;}, configurable:true});
check(grown.length===9 && JSON.stringify(grown)==="[1,2,3,null,null,6,7,null,9]");
Object.defineProperty(grown, 1, {value:0, enumerable:true});
Object.defineProperty(grown, "4294967295", {value:0});
check(grown.length===9 && grown[1]===0);
grown.length=5; check(grown[5]===undefined && !(8 in grown));
Object.defineProperty(grown, "length", {value:2});
check(grown.length===2 && Object.keys(grown).join()==="0,1");
Object.defineProperty(grown, "length", {value:4, enumerable:false});
Object.defineProperty(grown, "length", {});
check(grown.length===4 && grown[2]===undefined);
let lengthErrors=[];
for (const bad of [{value:-1}, {value:1, enumerable:true}, {get:function(){return 1;}}, {set:undefined}])
  try { Object.defineProperty(grown, "length", bad); } catch(e) { lengthErrors.push(e.name); }
check(lengthErrors.join()==="RangeError,TypeError,TypeError,TypeError");
check(grown.length===4 && Object.keys(grown).join()==="0,1");
Object.defineProperty(box, "la"+"zy", {get:function(){return this.name+1;}});
check(box.lazy===5 && "text"["length"]===4 && "text"["1"]==="e" && "text"[1]==="e");
let wide={}; for (let i=0;i<40;i++) { wide["k"+String(i)]=i; wide[i]=-i; }
let total=0; for (const k in wide) total+=wide[k];
check(total===0 && wide.k39===39 && wide["39"]===-39 && Object.keys(wide).length===80);
let keyErrors=[];
for (const bad of [()=>null[7], ()=>undefined[joined], ()=>{"s"[7]=1;}, ()=>missing_name, ()=>missing_count++])
  try { bad(); } catch(e) { keyErrors.push(e.message); }
check(keyErrors.join("|")==="cannot read '7' from null|cannot read 'name' from undefined|cannot set '7' on primitive|missing_name is not defined|missing_count is not defined");
// Attributes hold, and strict code hears about it.
function refused(rows) { return rows.map(row => { try { row(); return "allowed"; } catch(e) { return e.name; } }).join(); }
let locked={open:1};
Object.defineProperty(locked, "x", {value:1});
Object.defineProperty(locked, "half", {get:function(){return "got";}, configurable:true});
check(refused([()=>{locked.x=2;}, ()=>delete locked.x, ()=>{locked.half=1;}, ()=>{Object.create(locked).x=2;},
  ()=>Object.defineProperty(locked, "x", {value:2}), ()=>Object.defineProperty(locked, "x", {enumerable:true}),
  ()=>{NaN=1;}, ()=>delete [].length, ()=>{Math.PI=3;}, ()=>Object.defineProperty({}, "y", {get:function(){}, writable:true})])
  ==="TypeError,TypeError,TypeError,TypeError,TypeError,TypeError,TypeError,TypeError,TypeError,TypeError");
check(locked.x===1 && NaN!==NaN && Object.keys(locked).join()==="open");
// Redefining keeps whatever the descriptor leaves out.
Object.defineProperty(locked, "x", {value:1}); Object.defineProperty(locked, "x", {});
Object.defineProperty(locked, "open", {writable:false});
Object.defineProperty(locked, "half", {set:function(v){this.open2=v;}}); locked.half=7;
check(locked.half==="got" && locked.open2===7 && locked.open===1 && Object.keys(locked).join()==="open,open2");
Object.defineProperty(locked, "half", {value:3, enumerable:true}); check(locked.half===3 && delete locked.half);
let stuck=[1,2,3,4]; Object.defineProperty(stuck, 1, {configurable:false});
check(refused([()=>{stuck.length=0;}])==="TypeError" && stuck.length===2);
Object.defineProperty(stuck, "length", {writable:false});
check(refused([()=>stuck.push(1), ()=>{stuck[2]=1;}, ()=>stuck.pop()])==="TypeError,TypeError,TypeError" && stuck.join()==="1,2");
let made=Object.create({a:1}, {b:{value:2, enumerable:true}, c:{value:3}});
check(made.a+made.b+made.c===6 && Object.keys(made).join()==="b");
// for-in lists inherited names once, none that are hidden or already gone.
function listed(v) { let r=[]; for (const k in v) r.push(k); return r.join(); }
function Base() { this.own=1; this[2]=1; }
Base.prototype={own:0, shared:1, 1:1, constructor:Base};
let derived=new Base(); Object.defineProperty(derived, "shared", {value:0});
check(listed(derived)==="2,own,1,constructor" && listed("ab")==="0,1" && listed(null)==="" && listed(5)==="" && listed(JSON)==="");
(function(){ let o={a:1,b:2,c:3,d:4}, r=[], f=[]; for (var k in o) { delete o.b; delete o.d; if (k==="a") continue; const j=k; r.push(j); f.push(()=>j); }
  function late(){return r;} check(late().join()==="c" && f[0]()==="c" && k==="c"); })();
// __proto__ reaches the prototype, except where it is an ordinary key.
let base={z:3}, linked={__proto__:base, a:1};
check(linked.z===3 && linked.__proto__===base && Object.keys(linked).join()==="a" && !linked.hasOwnProperty("__proto__"));
check(({["__proto__"]:1}).hasOwnProperty("__proto__") && JSON.parse('{"__proto__":1}').hasOwnProperty("__proto__") && (5).__proto__===Number.prototype);
linked.__proto__=null; check(linked.z===undefined && linked.toString===undefined);
check(refused([()=>{base.__proto__=Object.create(base);}])==="TypeError" && ({__proto__:5}).__proto__===Object.prototype);
// A hole is not an element, and what a string or array builds in is its own.
let holes=[3,,1,,], met=[]; holes.forEach((v,i)=>met.push(i));
check(holes.length===4 && !(1 in holes) && met.join()==="0,2" && Object.keys(holes).join()==="0,2" && holes.indexOf(undefined)===-1);
check(holes.reduce((a,b)=>a+b)===4 && !(1 in holes.slice(0,2)) && holes.slice(2).length===2 && !(1 in holes.map(v=>v)) && listed(holes)==="0,2");
let boxed=new String("héy");
check(boxed.length===3 && boxed[1]==="é" && Object.keys(boxed).join()==="0,1,2" && boxed.hasOwnProperty("length") && [].hasOwnProperty("length") && "ab".hasOwnProperty(1));
check(Object("a").length===1 && typeof Object(1)==="object" && Object(1).valueOf()===1 && Object.create([1,2]).length===2 && Object.keys("ab").join()==="0,1");
check((function(){ let r=0; for (const v of arguments) r+=v; return !Array.isArray(arguments) && arguments.length===2 && JSON.stringify(arguments)==='{"0":1,"1":2}' && r===3; })(1,2));
// A function knows its name, length and text without storing them.
let first=function(a,b){}, second=()=>1, third=(function(){}), fourth; fourth=function(){};
let keyed={m(){}, "a b":function(){}, 5:()=>1, ["c"+"d"]:function(){}, own:function real(){}, same:third};
check([first.name, second.name, third.name, fourth.name].join()==="first,second,third,fourth");
check([keyed.m.name, keyed["a b"].name, keyed[5].name, keyed.cd.name, keyed.own.name, keyed.same.name].join()==="m,a b,5,cd,real,third");
check((0,function(){}).name==="" && (true?()=>1:0).name==="" && Object.keys.name==="keys" && isNaN.name==="isNaN");
check([first.length, Math.max.length, Object.keys.length, [].push.length, Function.prototype.length].join()==="2,2,1,1,0");
check(Object.keys(first).length===0 && listed(first)==="" && first.hasOwnProperty("name") && first.hasOwnProperty("length") && first.hasOwnProperty("prototype"));
check(refused([()=>{first.name="x";}, ()=>delete first.prototype, ()=>new keyed.m(), ()=>new Math.max(), ()=>({}) instanceof second])==="TypeError,TypeError,TypeError,TypeError,TypeError");
Object.defineProperty(first, "name", {value:"other"}); check(first.name==="other" && first.length===2);
check(delete first.length && first.length===0 && !first.hasOwnProperty("length") && keyed.m.prototype===undefined);
check(String(function  foo ( a,b ) { return a; })==="function  foo ( a,b ) { return a; }" && String((a, b) => a /* c */ + b)==="(a, b) => a /* c */ + b");
check(String({ m ( x ) { return "}"; } }.m)==='m ( x ) { return "}"; }' && String(check)===check.toString() && String(Math.max)==="function max() { [native code] }");
check(typeof Function.prototype==="function" && Function.prototype()===undefined);
let kindOf=Object.prototype.toString, kinds=[null,undefined,1,"",true,[],{},check,/a/,Error(),Math,JSON,new String("")];
check(kinds.map(v=>kindOf.call(v).slice(8,-1)).join()==="Null,Undefined,Number,String,Boolean,Array,Object,Function,RegExp,Error,Math,JSON,String");
check((function(){return kindOf.call(arguments);})()==="[object Arguments]" && [1,2].toString("-")==="1,2");
// Errors hide what they carry, and objects convert by either method.
let thrown; try { null.x; } catch(e) { thrown=e; }
check(!thrown.hasOwnProperty("name") && Object.keys(thrown).length===0 && thrown.name==="TypeError" && JSON.stringify(thrown)==="{}");
check(Error("x",{cause:3}).cause===3 && "cause" in Error("x",{cause:undefined}) && !("cause" in Error("x")) && TypeError.__proto__===Error);
check(Error.prototype.toString.call({})==="Error" && Error.prototype.toString.call({name:"N",message:"M"})==="N: M");
check(String({toString:()=>({}), valueOf:()=>4})==="4" && refused([()=>String({toString:()=>({}), valueOf:()=>({})}), ()=>String(Object.create(null))])==="TypeError,TypeError");
// New arrays are filled whatever the prototype of arrays says.
Object.defineProperty(Array.prototype, 0, {set:function(){throw "assigned";}, get:function(){return "inherited";}, configurable:true});
check([1,2].slice(0)[0]===1 && [1].map(v=>v+1)[0]===2 && [3].filter(()=>true)[0]===3 && "a b".split(" ")[0]==="a" && JSON.parse("[4]")[0]===4 && Object.keys({k:1})[0]==="k");
let given=[,1]; check(given[0]==="inherited" && refused([()=>{try{given[0]=1;}catch(e){if(e==="assigned")null.x;}}])==="TypeError");
delete Array.prototype[0]; check(given[0]===undefined);
