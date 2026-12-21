let score: number = 40;
{
  let score: string = "nested";
  score += "!";
  if (score !== "nested!") throw "typed shadow";
}
function plus(x: number, y: number): number { return x + y; }
const double = (x: number): number => plus(x, x);
const ok: boolean = double(score + 2) === 84;
if (!ok) throw "typed call";
function logValue(v: any): void { return; }
logValue({value: 1});

const choose = (yes: boolean): string => yes ? "ok" : "no";
if (choose(true) !== "ok") throw "typed conditional";
let dynamic: any = 1;
dynamic = "changed";
var total: number = 0;
for (let i: number = 0; i < 3; i++) total += i;
if (total !== 3) throw "typed loop";
function capture(n: number) { return (x: number): number => n + x; }
if (capture(40)(2) !== 42) throw "typed closure";
