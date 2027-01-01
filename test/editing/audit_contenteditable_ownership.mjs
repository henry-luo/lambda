// D10.2.1 ownership guard: package policy must not reappear in native edit
// mechanisms. The audit reports a stable inventory under temp/ for CI review.
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { join } from 'node:path';

// D9.1.3v2 places the engine sources inside the selected Radiant checkout.
const engine = join(process.env.RADIANT_ROOT || 'radiant', 'radiant');
const mechanism_files = [
    join(engine, 'editing_dom_waist.cpp'),
    'lambda/module/radiant/radiant_module.cpp',
    'lambda/module/radiant/radiant_dom_bridge.cpp'
];
const legacy_roots = [
    engine,
    'lambda/dom',
    'lambda/module/radiant'
];
const policy_literals = [
    'bold', 'italic', 'underline', 'strikethrough', 'insertParagraph',
    'formatBlock', 'insertOrderedList', 'insertUnorderedList', 'createLink',
    'insertImage'
];
const legacy_channels = [
    'pending_dom_edit',
    'dom_edit_set_pending',
    'dom_edit_clear_pending',
    'dom_edit_prepare_pending',
    'dom_edit_apply_epoch',
    'dom_edit_caret_node',
    'dom_edit_caret_offset',
    's_dom_edit_apply_epoch',
    's_dom_edit_caret_node',
    's_dom_edit_caret_u16'
];

async function text(path) {
    return readFile(path, 'utf8');
}

const policy_hits = [];
for (const source_file of mechanism_files) {
    const source = await text(source_file);
    // Font weights, slants and math glyph metrics share words with edit
    // commands. Keep checking every edit literal outside those native helpers.
    const non_font_source = source.replace(
        /^static [^\n{]+\bradiant_(?:font|math)_\w+\([^;{]*\)\s*\{[^]*?^\}/gm, '');
    for (const literal of policy_literals) {
        const scope = literal === 'bold' || literal === 'italic' ? non_font_source : source;
        if (scope.includes(`"${literal}"`)) policy_hits.push({ source_file, literal });
    }
}

// Keep the legacy channel search finite and reviewable rather than treating
// generic `undo`/`redo` event labels as contenteditable policy: form controls
// retain their independently owned value history.
const { execFileSync } = await import('node:child_process');
const legacy_hits = [];
for (const channel of legacy_channels) {
    let output = '';
    try {
        output = execFileSync('rg', ['-l', '--glob', '*.{c,cc,cpp,h,hpp}', channel, ...legacy_roots], {
            encoding: 'utf8'
        }).trim();
    } catch (error) {
        if (error.status !== 1) throw error;
    }
    for (const source_file of output ? output.split('\n') : []) {
        legacy_hits.push({ channel, source_file });
    }
}

const report = {
    ruling: 'D10.2.1',
    mechanism_files,
    policy_literals,
    legacy_channels,
    policy_hits,
    legacy_hits,
    pass: policy_hits.length === 0 && legacy_hits.length === 0
};
await mkdir('temp', { recursive: true });
await writeFile('temp/contenteditable-ownership-audit.json', `${JSON.stringify(report, null, 2)}\n`);
console.log(JSON.stringify(report));
if (!report.pass) process.exitCode = 1;
