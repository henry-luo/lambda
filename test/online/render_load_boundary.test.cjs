const {test}=require('node:test');
const assert=require('node:assert/strict');
const {renderFixtures,serveFixtureResources,layoutCount,loggedResult,rgb}=require('./render_fixture.cjs');
const fixtures=require('./load_boundary_fixtures.cjs');
const render=renderFixtures('load-boundary'),records=new Map();
const origin=serveFixtureResources(fixtures.serverHandler(records,()=>origin()));
for(const fixture of fixtures.cases)test('window.load boundary: '+fixture.name,async()=>{
    const id=fixture.name, row={mode:id,events:[],release:[]};records.set(id,row);
    const optionalCompletion = id === 'lazy-sibling'
        ? new Promise(resolve => { row.finishOptional = resolve; }) : null;
    const {log}=await render(id,{url:origin()+'/page?id='+id},
        {...process.env,LAMBDA_POST_LOAD_SETTLE_MS:'1000'});
    if (optionalCompletion) {
        // the optional response can finish after the snapshot has been written.
        assert.ok(row.events.includes('optional-start'));
        await optionalCompletion;
    }
    fixtures.check(assert,fixture,row,loggedResult(log,'LOAD_BOUNDARY_RESULT'));
});

for (const [id, pixel] of [
    ['postload-image', [0, 255, 0]],
    ['late-postload-image', [255, 0, 0]],
]) test('window.load image follow-up at the selected frame: ' + id, async () => {
    records.set(id, {mode:id, events:[], release:[]});
    const {image} = await render(id, {url:origin()+'/page?id='+id},
        {...process.env, LAMBDA_POST_LOAD_SETTLE_MS:'1000', LAMBDA_CAPTURE_LOAD_CLOCK:'elapsed'});
    assert.deepEqual(rgb(image, 10, 10), pixel);
});

test('a ready fetch progresses while other transfers are waiting for data', async () => {
    const id = 'concurrent-fetch';
    const row = {mode:id, events:[], release:[]};
    records.set(id, row);
    const {image} = await render(id, {url:origin()+'/page?id='+id}, {
        ...process.env, UV_THREADPOOL_SIZE:'4',
        LAMBDA_POST_LOAD_SETTLE_MS:'1000', LAMBDA_CAPTURE_LOAD_CLOCK:'elapsed',
    });
    assert.equal(row.events.filter(event => event === 'held-start').length, 4);
    assert.ok(row.events.indexOf('ready') >= 0 &&
        row.events.indexOf('ready') < row.events.indexOf('held-end'), JSON.stringify(row.events));
    assert.deepEqual(rgb(image, 10, 10), [0, 255, 0]);
});

test('delivery of preloaded script bytes leaves the existing layout current', async () => {
    const runs = [];
    for (const id of ['script-preload','fetch-preload']) {
        const row = {mode:id, events:[], release:[]};
        records.set(id, row);
        const {log} = await render(id, {url:origin()+'/page?id='+id}, {
            ...process.env, LAMBDA_POST_LOAD_SETTLE_MS:'1000', LAMBDA_CAPTURE_LOAD_CLOCK:'elapsed',
            LAYOUT_PROFILE:'1',
        });
        assert.ok(row.events.indexOf('preload-start') >= 0);
        assert.ok(row.events.indexOf('preload-end') > row.events.indexOf('window-load'));
        assert.deepEqual(loggedResult(log,'SCRIPT_PRELOAD_RESULT'), {width:80, after:80, executed:false});
        runs.push(layoutCount(log));
    }
    assert.equal(runs[0], runs[1]);
});
