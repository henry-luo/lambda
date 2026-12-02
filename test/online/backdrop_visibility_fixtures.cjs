const fixtures=[
    {name:'visible backdrop preserves its foreground',style:'backdrop-filter:blur(8px)',red:true,blur:true},
    {name:'ordinary filter still blurs its foreground',style:'filter:blur(8px)',noBlur:true},
    {name:'transparent backdrop has no effect',style:'opacity:0;backdrop-filter:blur(8px)',hidden:true},
    {name:'transparent ancestor suppresses backdrop',style:'backdrop-filter:blur(8px)',hidden:true,ancestor:'opacity:0'},
    {name:'hidden backdrop has no effect',style:'visibility:hidden;backdrop-filter:blur(8px)',hidden:true},
    {name:'hidden ancestor suppresses backdrop',style:'backdrop-filter:blur(8px)',hidden:true,ancestor:'visibility:hidden'},
    {name:'display none ancestor suppresses backdrop',style:'backdrop-filter:blur(8px)',hidden:true,ancestor:'display:none'},
    {name:'hiding after measurement suppresses backdrop',style:'backdrop-filter:blur(8px)',hidden:true,ancestor:'',dynamic:true},
    {name:'visible child does not reveal hidden backdrop',style:'visibility:hidden;backdrop-filter:blur(8px)',childVisible:true,red:true,noBlur:true},
    {name:'ordinary filter still affects visible child',style:'visibility:hidden;filter:blur(8px)',childVisible:true,noBlur:true},
];
const lime = [0, 255, 0], blue = [0, 0, 255];
const magenta = [255, 0, 255], yellow = [255, 255, 0];
const clippedFixtures = [
    {
        name: 'backdrop blur leaves pixels above and below the border unchanged',
        style: 'left:40px;top:70px;width:220px;height:100px;backdrop-filter:blur(10px)',
        unchanged: [[149, 62, lime], [150, 62, blue], [149, 178, lime], [150, 178, blue]],
        mixed: [149, 90],
    },
    {
        name: 'backdrop filtering respects asymmetric elliptical corners',
        style: 'left:40px;top:70px;width:220px;height:100px;border-radius:40px 70px 20px 5px / 42px 24px 20px 5px;backdrop-filter:invert(1)',
        unchanged: [[42, 72, lime], [258, 72, blue]],
        filtered: [[65, 96, magenta], [248, 112, yellow]],
    },
    {
        name: 'backdrop filtering follows its rotated and translated border',
        style: 'left:40px;top:70px;width:140px;height:100px;transform:translateX(100px) rotate(45deg);backdrop-filter:invert(1)',
        unchanged: [[70, 100, lime], [139, 49, lime], [280, 55, blue]],
        filtered: [[210, 104, yellow]],
    },
];
function fixtureHtml(f, withForeground = true){
    const ancestor=f.ancestor!==undefined;
    return '<!doctype html><style>body{margin:0;background:lime;height:800px}'+
        '.underlay{position:absolute;left:150px;top:0;width:150px;height:200px;background:blue}'+
        '.panel{position:absolute;left:0;top:0;width:300px;height:200px;'+f.style+'}'+
        '.child{position:absolute;left:100px;top:50px;width:100px;height:100px;background:red;'+(f.childVisible?'visibility:visible':'')+'}'+
        '</style><div class=underlay></div>'+(ancestor?'<div id=wrapper style="'+f.ancestor+'">':'')+
        '<div class=panel>'+(withForeground?'<div class=child></div>':'')+'</div>'+(ancestor?'</div>':'')+
        (f.dynamic?'<script>document.getElementById("wrapper").getBoundingClientRect();document.getElementById("wrapper").style.display="none";</script>':'');
}
module.exports={fixtures,clippedFixtures,fixtureHtml};
