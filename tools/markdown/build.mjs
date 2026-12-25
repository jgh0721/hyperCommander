import {build} from 'esbuild';
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
// The page loads bundle.js only. Each library below is a script of its own that the first document using it loads
// (library() in renderer.js); classic scripts, because the page's qrc: origin cannot import modules.
const common={bundle:true,minify:true,format:'iife',target:'chrome120',legalComments:'linked'};
await build({...common,entryPoints:['web/renderer.js'],outfile:'web/bundle.js'});
for(const [name,source] of Object.entries({katex:'katex',mermaid:'mermaid',highlight:'highlight.js/lib/common'}))
    await build({...common,stdin:{contents:`import library from '${source}';(globalThis.hcMarkdownLibraries??={}).${name}=library;`,resolveDir:process.cwd()},outfile:`web/lib/${name}.js`});
fs.copyFileSync('node_modules/katex/dist/katex.min.css','web/katex.min.css');
fs.cpSync('node_modules/katex/dist/fonts','web/fonts',{recursive:true});
// Start from an empty folder so notices of packages that left the dependency tree do not linger.
fs.rmSync('licenses',{recursive:true,force:true});fs.mkdirSync('licenses',{recursive:true});
// Include transitive runtime license texts, not just top-level package notices.
function licenses(dir){for(const d of fs.readdirSync(dir,{withFileTypes:true})){if(!d.isDirectory()||d.name.startsWith('.'))continue;const p=path.join(dir,d.name);if(d.name.startsWith('@')){licenses(p);continue;}const pkg=path.join(p,'package.json');if(!fs.existsSync(pkg))continue;const info=JSON.parse(fs.readFileSync(pkg));for(const f of fs.readdirSync(p))if(/^(licen[sc]e|copying|notice)(\.|$)/i.test(f)&&fs.statSync(path.join(p,f)).isFile())fs.copyFileSync(path.join(p,f),path.join('licenses',info.name.replaceAll('/','_')+'-'+f));if(fs.existsSync(path.join(p,'node_modules')))licenses(path.join(p,'node_modules'));}}
licenses('node_modules');
const files=[];function scan(dir){for(const d of fs.readdirSync(dir,{withFileTypes:true})){const p=path.join(dir,d.name);if(d.isDirectory())scan(p);else{let b=fs.readFileSync(p);if(!/\.(woff2?|ttf)$/i.test(p)){b=Buffer.from(b.toString().replace(/\r?\n/g,"\r\n"));fs.writeFileSync(p,b);}files.push({path:p.replaceAll('\\','/'),bytes:b.length,sha256:crypto.createHash('sha256').update(b).digest('hex')});}}}scan('web');scan('licenses');
// Bundled from the EPUB sources (the scroll-intent rule shared with the reST and EPUB previews). Listed so that
// CMake stops when it changes without a rebuilt bundle; its bytes stay as they are (the EPUB runtime pins them).
for(const p of ['../epub/web/previewScrollIntent.js']){const b=fs.readFileSync(p);files.push({path:p,bytes:b.length,sha256:crypto.createHash('sha256').update(b).digest('hex')});}
fs.writeFileSync('assets.json',JSON.stringify({schemaVersion:1,files},null,2).replace(/\n/g,'\r\n')+'\r\n');
