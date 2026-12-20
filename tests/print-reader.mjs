// SPDX-License-Identifier: MIT
// Use the browser decoder with the same standard Blob, WebCrypto and streams APIs.
import { readFile } from 'node:fs/promises';
import { openAsBlob } from 'node:fs';
import { runInNewContext } from 'node:vm';
import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';

const src = await readFile(new URL('../tools/lightprint.js',import.meta.url), 'utf8');
const reader = runInNewContext(src + '\nLightPrint', {
  Blob, TextDecoder, TextEncoder, crypto, DecompressionStream, CompressionStream, Response
});
const sha = data => createHash('sha256').update(data).digest('hex');
const ui = await readFile(new URL('../tools/darkroom.js',import.meta.url), 'utf8');
const use = (start,end) => {
  const pos = ui.indexOf(start), stop = ui.indexOf(end,pos);
  assert(pos >= 0 && stop > pos);
  return ui.slice(pos,stop);
};
const validate = runInNewContext([
  use('const names =','const original ='),
  use('function weights(', 'function unpackGains('),
  use('function validateGrade(', 'function loadGrade('),
  'validateGrade'].join('\n'), {});
const files = process.argv.slice(2);
const grade = files[0]?.endsWith('.json') ? JSON.parse(await readFile(files.shift(),'utf8')) : null;
assert(files.length,'Supply at least one print');
for (const path of files) {
  const blob = await openAsBlob(path);
  const x = await reader.open(blob, () => {});
  if (grade) {
    assert.equal(validate(grade,x.db).state.pick,grade.settings.pick);
    assert.throws(()=>validate({...grade,source:''},x.db));
  }
  assert.equal(sha(x.raw),x.db.hash);
  assert.equal(x.scene instanceof Blob, x.db.stage);
  if (x.scene) {
    const data = await reader.extract(x);
    assert.equal(sha(data),Buffer.from(await x.scene.slice(16,48).arrayBuffer()).toString('hex'));
  }
  if (x.db.master) assert.equal(sha(await reader.restore(x,()=>{})),x.db.source);
  console.log(JSON.stringify({compact:x.db.compact, stage:x.db.stage, master:x.db.master,
                              phases:x.db.phases.length, hash:x.db.hash}));
}
