// S1.8, S2.5.8, D10.2.2v2: standalone math retains native lexical behavior.
let native=input("test/lambda/math/fixtures/math_standalone_raw_native.json","json")^;
let checked=[for(entry in native.cases) {
 let result=parse(entry.source,{type:"math"}) ^ {null};
 {source:entry.source,match:result!=null and parse(format(result,"json")^,{type:"json"})^==entry.math}
}];
{cases:len(checked),failures:[for(result in checked where not result.match) result]}
