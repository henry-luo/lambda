// Compare three-vrm renders of the legacy material and converted avatar.
const http=require('http');
const fs=require('fs');
const path=require('path');
const puppeteer=require('puppeteer');
const root=process.cwd();
(async()=>{
    const server=http.createServer((request,response)=>{
        const file=path.resolve(root,'.'+decodeURIComponent(request.url.split('?')[0]));
        if (!file.startsWith(root+path.sep)) {response.writeHead(403);response.end();return;}
        try {response.setHeader('Content-Type',file.endsWith('.png')?'image/png':file.endsWith('.vrm')?'model/gltf-binary':
            file.endsWith('.html')?'text/html':'text/javascript');response.end(fs.readFileSync(file));}
        catch {response.writeHead(404);response.end();}
    });
    await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
    const browser=await puppeteer.launch({executablePath:process.env.CHROME_HEADLESS_SHELL,headless:true,
        args:['--use-gl=angle','--use-angle=swiftshader','--enable-unsafe-swiftshader']});
    try {
        const page=await browser.newPage();page.on('pageerror',error=>console.error(error));
        await page.setViewport({width:320,height:320,deviceScaleFactor:1});
        const [source,converted,screenshot]=process.argv.slice(2);
        const query=new URLSearchParams();
        if(source) query.set('source',source);
        if(converted) query.set('converted',converted);
        await page.goto(`http://127.0.0.1:${server.address().port}/test/demo/js/tools/glb/mtoon_conversion_reference.html?${query}`);
        await page.waitForFunction('globalThis.mtoonConversionReady === true',{timeout:30000});
        await page.screenshot({path:screenshot || 'temp/glb-vrm/version-mtoon-converted.png'});
        const metrics=await page.evaluate(()=>globalThis.mtoonConversionPixels.map(([a,b])=>{
            let max=0,changed=0,total=0,foreground=0;
            for(let i=0;i<a.length;i+=4) {let pixel=0,contrast=0;for(let c=0;c<3;c++){
                const d=Math.abs(a[i+c]-b[i+c]);max=Math.max(max,d);pixel=Math.max(pixel,d);total+=d;
                contrast=Math.max(contrast,Math.abs(a[i+c]-a[c]));
            }if(pixel>3)changed++;if(contrast>3)foreground++;}
            return {max,changedPixelsOver3:changed,meanRgbError:total/(320*320*3),foregroundPixels:foreground};
        }));
        console.log(JSON.stringify({browser:await browser.version(),threeVrm:'3.5.5',weights:[0,0.5,1],metrics}));
        if(metrics.some(m=>m.foregroundPixels<50 || m.changedPixelsOver3>20 || m.meanRgbError>0.01))
            throw new Error('converted MToon image differs or the avatar is not visible');
    } finally {await browser.close();server.close();}
})().catch(error=>{console.error(error);process.exit(1)});
