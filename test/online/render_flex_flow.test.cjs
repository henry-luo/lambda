const {test} = require('node:test');
const assert = require('node:assert/strict');
const {renderFixtures, loggedResult} = require('./render_fixture.cjs');

const render = renderFixtures('flex-flow');

test('flex-flow and its longhands share cascade winners in layout and CSSOM', async () => {
    const source = `<!doctype html><style>
        .flex { display: flex; width: 110px; height: 100px;
            align-content: start; align-items: start }
        .flex > span { flex: none; width: 60px; height: 20px }
        #responsive { flex-flow: row }
        @media (min-width: 800px) { #responsive { flex-direction: column } }
        #reverse { flex-direction: column; flex-flow: row }
        #wrap { flex-flow: column nowrap; flex-wrap: wrap; flex-direction: row }
        #reset { flex-direction: column; flex-flow: wrap }
        #important { flex-flow: column !important; flex-direction: row }
        #invalid { flex-flow: column; flex-flow: row column; flex-wrap: normal }
        @layer base, override;
        @layer base { #rollback { flex-flow: column } }
        @layer override { #rollback { flex-direction: row; flex-flow: revert-layer } }
        #variable { --flow: wrap column; flex-flow: var(--flow); flex-wrap: nowrap }
        #ancestor { flex-flow: column wrap }
        #inherited { flex-flow: inherit }
    </style>
    ${['responsive', 'reverse', 'wrap', 'reset', 'important', 'invalid', 'rollback', 'variable']
        .map(id => `<div class="flex" id="${id}"><span></span><span></span></div>`).join('')}
    <div id="ancestor"><div class="flex" id="inherited"><span></span><span></span></div></div>
    <div class="flex" id="inline"><span></span><span></span></div>
    <script>
        function measure(element) {
            const {x, y} = element.getBoundingClientRect();
            const item = element.lastElementChild.getBoundingClientRect();
            return [getComputedStyle(element).flexFlow, item.x - x, item.y - y];
        }
        const result = {};
        for (const element of document.querySelectorAll('.flex')) result[element.id] = measure(element);
        const rule = document.styleSheets[0].cssRules[2].style;
        result.rule = [rule.flexFlow, rule.flexDirection, rule.flexWrap];
        const inline = document.getElementById('inline');
        inline.style.flexFlow = 'wrap column';
        result.inline = [inline.style.flexFlow, inline.style.flexDirection,
            inline.style.flexWrap, ...measure(inline)];
        inline.style.flexDirection = 'row';
        result.changed = [inline.style.flexFlow, ...measure(inline)];
        inline.style.removeProperty('flex-wrap');
        result.removed = [inline.style.flexFlow, ...measure(inline)];
        console.log('FLEX_FLOW_RESULT', JSON.stringify(result));
    </script>`;
    const {log} = await render('flex-flow-cascade', source);
    assert.deepEqual(loggedResult(log, 'FLEX_FLOW_RESULT'), {
        responsive: ['column nowrap', 0, 20],
        reverse: ['row nowrap', 60, 0],
        wrap: ['row wrap', 0, 20],
        reset: ['row wrap', 0, 20],
        important: ['column nowrap', 0, 20],
        invalid: ['column nowrap', 0, 20],
        rollback: ['column nowrap', 0, 20],
        variable: ['column nowrap', 0, 20],
        inherited: ['column wrap', 0, 20],
        rule: ['row', 'row', 'nowrap'],
        inline: ['column wrap', 'column', 'wrap', 'column wrap', 0, 20],
        changed: ['wrap', 'row wrap', 0, 20],
        removed: ['', 'row nowrap', 60, 0]
    });
});
