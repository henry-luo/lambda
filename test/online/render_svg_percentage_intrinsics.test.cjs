const {test}=require('node:test'),assert=require('node:assert/strict');
const {renderFixtures,rgb,loggedResult}=require('./render_fixture.cjs');
const render=renderFixtures('svg-percentage-intrinsics');
const {card,fixtures}=require('./svg_percentage_intrinsic_fixtures.cjs');
for(const [name,options,height] of fixtures)test(name,async()=>{
    const {image}=await render(name.replaceAll(' ','-'),card(options));
    assert.deepEqual(rgb(image,200,height-30),[0,0,255],'media remains inside the card');
    assert.deepEqual(rgb(image,200,height+5),[255,255,255],'intrinsic estimate must not leave excess card height');
});

test('a ratio-only SVG fits the definite width of a column flex container', async () => {
    const {log} = await render('column-flex-svg', `<!doctype html><style>
        .bar { display: flex; align-items: center; min-height: 51px; }
        .row { display: grid; grid-template-columns: minmax(0, 1fr) auto minmax(0, 1fr);
               width: 100%; height: 100%; align-items: center; }
        .link { justify-self: start; display: flex; align-items: center; height: 100%; }
        .icon { display: flex; flex-flow: column; align-items: center; justify-content: center;
                width: 90px; height: 100%; }
        .control { width: 200px; height: 25px; }
        </style><div class="bar"><div class="row"><div class="link"><div class="icon">
        <svg width="100%" height="100%" viewBox="0 0 336 90"><rect width="336" height="90"/></svg>
        </div></div><div class="control"></div></div></div><script>
        const box = document.querySelector('svg').getBoundingClientRect();
        console.log('COLUMN_SVG', JSON.stringify({width: box.width}));
        </script>`);
    assert.deepEqual(loggedResult(log, 'COLUMN_SVG'), {width: 90});
});
