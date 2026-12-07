import http from 'node:http';
import {readFile} from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const root = path.dirname(fileURLToPath(import.meta.url));
const mime = {'.js':'text/javascript', '.mjs':'text/javascript', '.html':'text/html', '.wasm':'application/wasm', '.css':'text/css'};
export async function serve(port = 0, probe) {
    const server = http.createServer(async (req, res) => {
        const url = new URL(req.url, 'http://localhost').pathname;
        if (probe && url.startsWith('/probe/')) {
            try { await probe(url, req, res); } catch { res.writeHead(500); res.end(); }
            return;
        }
        const asset = /^\/(silurus|office)\/([\w.-]+)$/.exec(url);
        let filename;
        if (asset) {
            const pkg = asset[1] === 'office' ? '@p10node/office-engine' : '@silurus/ooxml';
            filename = path.join(root, 'node_modules', pkg, 'dist', asset[2]);
        } else if (url === '/' || url === '/adapter.js') {
            filename = path.join(root, url === '/' ? 'index.html' : 'adapter.js');
        }
        try {
            if (!filename) throw Error();
            const data = await readFile(filename);
            res.writeHead(200, {'Content-Type': mime[path.extname(filename)] || 'application/octet-stream'});
            if (probe && url === '/') res.end(data.toString() + '<script type="module" src="/probe/run.js"></script>');
            else res.end(data);
        } catch { res.writeHead(404); res.end(); }
    });
    await new Promise((resolve,reject) => server.once('error',reject).listen(port, '127.0.0.1', resolve));
    return server;
}
if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    const server = await serve(Number(process.argv[2] || 0));
    console.log('http://127.0.0.1:' + server.address().port);
}
