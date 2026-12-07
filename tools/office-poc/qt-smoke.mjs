import { readFile } from 'node:fs/promises';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { serve } from './server.mjs';

const [qml, fixtures] = process.argv.slice(2);
if (!qml || !fixtures) throw Error('Usage: node qt-smoke.mjs path/to/qml.exe fixtures');
const formats = ['docx','xlsx','pptx'];
const finished = Promise.withResolvers();
const records = [];
// The probe page runs in the QML WebEngineView. Only generated sample names are served.
async function checkInQt() {
    try {
        for (const format of ['docx','xlsx','pptx']) {
            const source = await (await fetch('/probe/sample.'+format)).blob();
            for (const engine of ['Silurus','office-engine']) {
                const file = new File([source], 'sample.'+format);
                const {client,openMs} = await officeProbe.openDocument(file,engine,engine === 'office-engine');
                let roundTrip;
                if (client && format === 'xlsx') {
                    await client.call('xlsx.set',0,[{r:0,c:1,input:'Qt-재열기'}]);
                    const exported = new File([await client.call('save')],file.name);
                    const reopened = await officeProbe.openDocument(exported,engine,false);
                    await reopened.client.call('xlsx.load',0);
                    roundTrip = (await reopened.client.call('xlsx.cell',0,0,1))?.value;
                    if (roundTrip !== 'Qt-재열기') throw Error('Qt XLSX round trip mismatch');
                }
                await fetch('/probe/record', {method:'POST', body:JSON.stringify({engine,format,kind:client?.kind,roundTrip,openMs,agent:navigator.userAgent})});
            }
        }
        await fetch('/probe/complete', {method:'POST'});
    } catch (e) {
        await fetch('/probe/error', {method:'POST',body:String(e)});
    }
}
const server = await serve(41872,async (url,req,res) => {
    if (url === '/probe/run.js') {
        res.setHeader('Content-Type','text/javascript');
        res.end('('+checkInQt.toString()+')()');
    } else if (formats.some(ext=>url === '/probe/sample.'+ext)) {
        res.end(await readFile(path.join(fixtures,path.basename(url))));
    } else if (req.method === 'POST') {
        let data = '';
        for await (const chunk of req) {
            data += chunk;
            if (data.length > 4096) throw Error('Oversized result');
        }
        res.end();
        if (url === '/probe/record') { records.push(JSON.parse(data)); console.log(data); }
        if (url === '/probe/complete' && records.length === 6) finished.resolve();
        if (url === '/probe/error') finished.reject(Error(data));
    } else { res.writeHead(404); res.end(); }
});
const windowFile = fileURLToPath(new URL('./OfficePoc.qml',import.meta.url));
const child = spawn(qml,[windowFile],{stdio:'inherit',windowsHide:true});
child.once('exit',code=>finished.reject(Error('qml exited '+code)));
child.once('error',error=>finished.reject(error));
const timer = setTimeout(()=>finished.reject(Error('Qt document probe timed out')),90000);
try { await finished.promise; }
finally { clearTimeout(timer); child.kill(); server.closeAllConnections(); server.close(); }
