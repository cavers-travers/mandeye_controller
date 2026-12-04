'use strict';

const {test} = require('node:test');
const assert = require('node:assert/strict');
const {spawnSync} = require('node:child_process');
const crypto = require('node:crypto');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

test('the run summary verifies the raw bytes and links the packaged revision in the publishing repository', t => {
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'mandeye-summary-'));
  t.after(() => fs.rmSync(temp, {recursive: true, force: true}));
  const revision = 'a'.repeat(40);
  const filename = `mandeye-multisensor-bookworm-arm64-${revision}-a2.deb`;
  const digest = crypto.createHash('sha256').update('raw-deb').digest('hex');
  fs.mkdirSync(path.join(temp, 'packages'));
  fs.writeFileSync(path.join(temp, 'packages', filename), 'raw-deb');
  const summary = path.join(temp, 'summary');
  const env = {...process.env, RUNNER_TEMP: temp, PACKAGE: filename, GITHUB_STEP_SUMMARY: summary,
    GITHUB_SHA: revision, GITHUB_SERVER_URL: 'https://github.com', GITHUB_REPOSITORY: 'operator/controller',
    PACKAGE_URL: 'https://github.com/operator/controller/actions/runs/99/artifacts/23', ARTIFACT_DIGEST: digest};
  const verify = () => spawnSync('bash', ['.github/ci/package-summary.sh'], {env, encoding: 'utf8'});
  const valid = verify();
  assert.equal(valid.status, 0, valid.stderr);
  const text = fs.readFileSync(summary, 'utf8');
  for (const token of [filename, digest, env.PACKAGE_URL, `\`${revision}\``,
    `https://github.com/operator/controller/blob/${revision}/README.md`]) assert.ok(text.includes(token), token);
  fs.writeFileSync(summary, '');
  env.ARTIFACT_DIGEST = 'f'.repeat(64);
  assert.notEqual(verify().status, 0);
  assert.equal(fs.readFileSync(summary, 'utf8'), '');
});
