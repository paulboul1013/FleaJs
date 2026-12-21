let x = {valueOf(){ return 2; }};
if(x+1!==3 || x-1!==1 || !(x==2)) throw "valueOf";
if("1\0x"==1) throw "NUL truncation";
if("1"-1!==0 || "1"+1!=="11" || !(1=="1")) throw "coercion";
if(!(null==undefined) || null===undefined) throw "null equality";
