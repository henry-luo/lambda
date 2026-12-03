// Capture a pinned three-vrm material and compare its center pixels with the native render.
const http = require('http');
const fs = require('fs');
const path = require('path');
const puppeteer = require('puppeteer');
const root = process.cwd();
const rimCase = process.argv.includes('--rim');
const matcapCase = process.argv.includes('--matcap');
const matcapTransform = process.argv.includes('--matcap-transform');
const queueCase = process.argv.includes('--queue');
const outlineCase = process.argv.includes('--outline');
const uvCase = process.argv.includes('--uv');
const prefix = uvCase ? 'mtoon-uv' : outlineCase ? 'mtoon-outline' : queueCase ? 'mtoon-queue' : matcapTransform ? 'mtoon-matcap-transform' : matcapCase ? 'mtoon-matcap' : rimCase ? 'mtoon-rim' : 'mtoon';
(async () => {
    const server = http.createServer((request, response) => {
        const file = path.resolve(root,'.' + decodeURIComponent(request.url.split('?')[0]));
        if (!file.startsWith(root + path.sep)) { response.writeHead(403); response.end(); return; }
        try {
            response.setHeader('Content-Type',file.endsWith('.png') ? 'image/png' :
                file.endsWith('.html') ? 'text/html' : 'text/javascript');
            response.end(fs.readFileSync(file));
        } catch { response.writeHead(404); response.end(); }
    });
    await new Promise(resolve => server.listen(0,'127.0.0.1',resolve));
    const browser = await puppeteer.launch({executablePath:process.env.CHROME_HEADLESS_SHELL,headless:true,
        args:['--use-gl=angle','--use-angle=swiftshader','--enable-unsafe-swiftshader']});
    try {
        const page = await browser.newPage();
        page.on('pageerror',error => console.error(error));
        await page.setViewport({width:300,height:100,deviceScaleFactor:1});
        await page.goto(`http://127.0.0.1:${server.address().port}/test/demo/js/tools/glb/mtoon_reference.html${uvCase ? '?uv' : outlineCase ? '?outline' : queueCase ? '?queue' : matcapTransform ? '?matcap&transform' : matcapCase ? '?matcap' : rimCase ? '?rim' : ''}`);
        await page.waitForFunction('globalThis.mtoonReady === true');
        await page.screenshot({path:`temp/glb-vrm/${prefix}-three.png`});
        const result = await page.evaluate(async prefix => {
            const read = source => { const canvas=document.createElement('canvas'); canvas.width=300; canvas.height=100;
                const context=canvas.getContext('2d'); context.drawImage(source,0,0);
                return [50,150,250].map(x=>Array.from(context.getImageData(x,50,1,1).data)); };
            const native = new Image(); native.src=`/temp/glb-vrm/${prefix}-native.png`; await native.decode();
            const widths = source => { const canvas=document.createElement('canvas'); canvas.width=300; canvas.height=100;
                const context=canvas.getContext('2d'); context.drawImage(source,0,0);
                return [0,100,200].map(start=>{let n=0;for(let x=start;x<start+100;x++) {
                    const p=context.getImageData(x,50,1,1).data;if(p[0]>180 && p[1]<10 && p[2]<10)n++;}return n;}); };
            return {native:read(native),three:read(document.querySelector('canvas')),
                ...(prefix === 'mtoon-outline' ? {nativeWidths:widths(native),threeWidths:widths(document.querySelector('canvas'))} : {})};
        },prefix);
        console.log(JSON.stringify({...result,browser:await browser.version(),threeVrm:'3.5.5'}));
        if (result.native.some((pixel,i)=>pixel.some((value,c)=>Math.abs(value-result.three[i][c])>3)))
            throw new Error('MToon center colors differ by more than three levels');
        if (outlineCase && result.nativeWidths.some((width,i)=>width===0 || Math.abs(width-result.threeWidths[i])>2))
            throw new Error('MToon outline widths differ by more than two pixels');
    } finally { await browser.close(); server.close(); }
})().catch(error=>{console.error(error);process.exit(1)});
