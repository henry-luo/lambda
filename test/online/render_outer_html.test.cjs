const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, loggedResult, rgb} = require('./render_fixture.cjs');

const render = renderFixtures('outer-html');

const html = `<!doctype html><style>body{margin:0}#status{width:80px;height:80px;background:red}</style>
    <div id="status"></div><div id="heading"><i id="before"></i><span id="old">Old</span><i id="after"></i></div>
    <table><tbody><tr id="row"><td>Old cell</td></tr></tbody></table>
    <svg width="0" height="0"><g id="svg-slot"></g></svg>
    <script>
    var heading=document.getElementById('heading'), old=document.getElementById('old');
    var before=document.getElementById('before'), after=document.getElementById('after');
    var observer=new MutationObserver(function(){});
    observer.observe(heading,{childList:true});
    var observerRange=document.createRange();
    observerRange.setStart(old.firstChild,1);observerRange.collapse(true);
    var connected=[];
    customElements.define('x-outer-test',class extends HTMLElement{
        connectedCallback(){connected.push(this.parentNode===heading&&this.nextSibling.id==='sibling')}
    });
    window.insertedScriptRuns=0;
    old.outerHTML='<x-outer-test id="new">Re</x-outer-test><b id="sibling">ady</b><script>window.insertedScriptRuns++</scr'+'ipt>';
    if(typeof gc==='function')gc();
    var records=observer.takeRecords(), record=records[0];
    var replacement=document.getElementById('new'), sibling=document.getElementById('sibling');
    var row=document.getElementById('row');
    row.outerHTML='<tr id="fresh"><td>New cell</td></tr>';
    var fresh=document.getElementById('fresh');
    document.getElementById('svg-slot').outerHTML='<rect id="shape" width="1" height="1"></rect>';
    var shape=document.getElementById('shape');
    var fragment=document.createDocumentFragment(), holder=document.createElement('div'), branch=document.createElement('i');
    fragment.appendChild(holder);holder.appendChild(branch);
    branch.outerHTML='<em>Fragment</em>';
    var documentError='';
    try{document.documentElement.outerHTML='<html></html>'}catch(error){documentError=error.name}
    Promise.resolve().then(function(){
    var descriptor=Object.getOwnPropertyDescriptor(Element.prototype,'outerHTML'), brandError='';
    if(descriptor&&descriptor.set){
        try{descriptor.set.call({},'')}catch(error){brandError=error.name}
        if(replacement)descriptor.set.call(replacement,'<em id="reflect">Re</em>');
    }
    var reflected=document.getElementById('reflect');
    if(sibling)sibling.outerHTML=null;
    var result={
        heading:!!reflected&&reflected.textContent==='Re'&&before.nextSibling===reflected,
        removed:old.parentNode===null&&old.textContent==='Old'&&!!sibling&&sibling.parentNode===null,
        records:records.length===1&&record.target===heading&&record.removedNodes[0]===old&&
            record.addedNodes.length===3&&record.addedNodes[0]===replacement&&record.addedNodes[1]===sibling&&
            record.previousSibling===before&&record.nextSibling===after,
        range:observerRange.startContainer===heading&&observerRange.startOffset===1,
        connected:connected.length===1&&connected[0],
        table:!!fresh&&fresh.parentNode.localName==='tbody'&&fresh.cells[0].textContent==='New cell',
        svg:!!shape&&shape.namespaceURI==='http://www.w3.org/2000/svg',
        fragment:holder.firstChild.localName==='em'&&holder.firstChild.ownerDocument===document&&branch.parentNode===null,
        documentError:documentError,brandError:brandError,scriptInert:window.insertedScriptRuns===0
    };
    window.probeResult=result;
    if(Object.values(result).every(Boolean))document.getElementById('status').style.background='lime';
    console.log('OUTER_HTML_RESULT',JSON.stringify(result));
    });
    </script>`;

test('outerHTML replaces an element in its parent context', async () => {
    const {image, log} = await render('replace', html);
    const expected = {heading: true, removed: true, records: true, range: true, connected: true,
        table: true, svg: true, fragment: true, documentError: 'NoModificationAllowedError',
        brandError: 'TypeError', scriptInert: true};
    assert.deepEqual(loggedResult(log, 'OUTER_HTML_RESULT'), expected);
    assert.deepEqual(rgb(image, 40, 40), [0, 255, 0]);
});

test('outerHTML uses a body context for a fragment and leaves parentless elements alone', async () => {
    const {log} = await render('fragment', `<!doctype html><script>
        var fragment=document.createDocumentFragment(),old=document.createElement('i');
        var detached=document.createElement('span'),coercions=0;
        fragment.appendChild(old);
        try{old.outerHTML='<strong>New</strong>'}catch(error){window.fragmentError=error.name}
        try{detached.outerHTML={toString:function(){coercions++;return '<b>Ignored</b>'}}}
        catch(error){window.detachedError=error.name}
        window.probeResult={tag:fragment.firstChild.localName,text:fragment.textContent,
            removed:old.parentNode===null,error:window.fragmentError||'',
            detached:coercions===1&&detached.outerHTML==='<span></span>',detachedError:window.detachedError||''};
        console.log('OUTER_HTML_RESULT',JSON.stringify(window.probeResult));
        </script>`);
    assert.deepEqual(loggedResult(log, 'OUTER_HTML_RESULT'),
        {tag: 'strong', text: 'New', removed: true, error: '', detached: true, detachedError: ''});
});

test('innerHTML clears the subtree on null and converts other DOMString values', async () => {
    const {log} = await render('inner-html-null', `<!doctype html><div id="target"><b>old</b></div><script>
        const target = document.getElementById('target');
        const setter = Object.getOwnPropertyDescriptor(Element.prototype, 'innerHTML').set;
        target.innerHTML = null;
        const cleared = target.firstChild === null && target.innerHTML === '';
        target.innerHTML = 7;
        const number = target.textContent;
        setter.call(target, null);
        const reflected = target.firstChild === null && target.innerHTML === '';
        target.innerHTML = undefined;
        const missing = target.textContent;
        target.innerHTML = 'null';
        const literal = target.textContent;
        console.log('INNER_HTML_RESULT', JSON.stringify({cleared, number, reflected, missing, literal}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'INNER_HTML_RESULT'),
        {cleared:true, number:'7', reflected:true, missing:'undefined', literal:'null'});
});
