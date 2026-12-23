let x = {valueOf(){ return 2; }};
if(x+1!==3 || x-1!==1 || !(x==2)) throw "valueOf";
if("1\0x"==1) throw "NUL truncation";
if("1"-1!==0 || "1"+1!=="11" || !(1=="1")) throw "coercion";
if(!(null==undefined) || null===undefined) throw "null equality";
if("6"*"2"!==12 || "7"%4!==3 || "2"**3!==8 || ("5"&"3")!==1 || ("1"<<"3")!==8) throw "numeric strings";
if(!("10">9) || "10">"9" || !(null<1) || undefined>=0 || 1+null!==1 || 1+true!==2) throw "mixed order";
if(1+[2,3]!=="12,3" || !([1]==1) || [1]===1 || !(1!="2") || 1!="1") throw "objects";
if(-"3"!==-3 || +true!==1 || ~"1"!==-2 || !isNaN(+"x")) throw "unary";
let text="a"; text+=1; let count="5"; count-=2; count++;
if(text!=="a1" || count!==4) throw "compound";
// What strict code hears about, compatible code only finds unchanged.
let locked=Object.defineProperty({}, "x", {value:1}), half=Object.defineProperty({}, "y", {get:function(){return 2;}});
locked.x=2; half.y=3; Math.PI=3; "s".length=5; "s"[0]="t"; NaN=1;
if(locked.x!==1 || delete locked.x || half.y!==2 || Math.PI===3 || delete [].length || NaN===NaN) throw "ignored writes";
let kept=Object.create(locked); kept.x=5;
if(kept.x!==1 || kept.hasOwnProperty("x")) throw "inherited read-only";
