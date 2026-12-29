function first(target: any): any {
  console.log("first");
  return target;
}
function second(target: any): any {
  console.log("second");
  return target;
}

@first
class Top {}

{
  @first
  @second
  class InBlock {}
  console.log("block");
}

function test() {
  console.log("function");
  @second
  class Last {}
}
test();

switch (1) {
  case 1:
    @first
    class InCase {}
    console.log("case");
    break;
}

namespace Outer {
  namespace Inner {
    export const value = 42;
  }
  console.log(Inner.value);
}
