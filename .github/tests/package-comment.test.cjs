'use strict';

const {test} = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const {currentRun, availability, bodyFor, canReplace, publish} = require('../ci/package-comment.cjs');
const head = 'a'.repeat(40);
const merge = 'b'.repeat(40);
const base = {repo: {id: 20}, ref: 'main'};
const pr = {number: 5, state: 'open', base, head: {repo: {id: 10}, sha: head, ref: 'branch'},
  created_at: '2026-01-01', merge_commit_sha: merge};
const run = {id: 123, run_number: 22, run_attempt: 1, status: 'completed', conclusion: 'success',
  path: '.github/workflows/build-deb.yml', event: 'pull_request', display_title: `Bookworm ARM64 PR 5 ${merge}`,
  head_sha: head, head_branch: 'branch', head_repository: {id: 10, owner: {login: 'fork'}},
  workflow_id: 50, created_at: '2026-05-01', pull_requests: []};
const artifact = {id: 321, name: `mandeye-multisensor-bookworm-arm64-${merge}-a1.deb`,
  workflow_run: {id: 123}, expires_at: '2099-01-01T10:00:00Z', digest: 'sha256:' + 'c'.repeat(64), expired: false};
const repoUrl = 'https://github.com/base/repo';
function render(r, a, p = pr) {
  return bodyFor(repoUrl, p, r, a);
}
function available(r = run, items = [artifact], direct = '') {
  return availability(r, items, direct, merge, Date.now(), r?.run_attempt);
}

test('revisions include both head and current test merge; a historic matrix rerun has no standing', () => {
  const historical = {...run, display_title: 'old PR title', run_attempt: 99};
  assert.equal(currentRun([historical, run], pr), run);
  assert.equal(currentRun([run], {...pr, merge_commit_sha: 'd'.repeat(40)}), undefined);
  assert.equal(currentRun([run], {...pr, head: {...pr.head, sha: 'e'.repeat(40)}}), undefined);
  assert.equal(currentRun([{...run, head_repository: {id: 11}}], pr), undefined);
  assert.equal(currentRun([{...run, pull_requests: [{number: 6, base}]}], pr), undefined);
});

test('older runs and attempts finishing last cannot supersede the latest incomplete build', () => {
  const pending = {...run, run_number: 23, run_attempt: 2, status: 'in_progress', conclusion: null};
  const late = {...run, run_number: 23};
  assert.equal(currentRun([run, pending, late], pr), pending);
  const old = render(late, {state: 'ready', digest: 'c'.repeat(64), expiry: 'soon', id: 8});
  const fresh = render(pending, available(pending));
  assert.equal(canReplace(fresh, old), false);
  assert.equal(canReplace(fresh, render({...run, run_attempt: 9}, available())), false);
  assert.equal(canReplace(old, fresh), true);
  assert.doesNotMatch(fresh, /\/artifacts\//);
});

test('a late upload from an older attempt can neither supply nor replace the new raw file', () => {
  const second = {...run, run_attempt: 2};
  const fromSecond = {...artifact, id: 333, name: artifact.name.replace('-a1.deb', '-a2.deb')};
  assert.equal(available(second, [artifact]).state, 'unavailable');
  assert.equal(available(second, [fromSecond, artifact]).id, 333);
  assert.equal(available(run, [fromSecond, artifact]).state, 'unavailable');
});

test('signed-in link, install guide, head, test merge, raw artifact checksum and expiry use platform metadata', () => {
  const text = render(run, available());
  for (const token of ['sign in', head, merge, 'c'.repeat(64), '2099-01-01T10:00:00.000Z',
    `${repoUrl}/actions/runs/123/artifacts/321`, `${repoUrl}/blob/${merge}/README.md`]) assert.ok(text.includes(token));
  assert.ok(text.startsWith('<!-- mandeye-arm64-packages -->'));
});

test('failure, cancellation, expired, deleted, contradictory and malformed artifact states contain no download', () => {
  const cases = [
    [available({...run, conclusion: 'failure'}), 'failed'],
    [available({...run, conclusion: 'cancelled'}), 'cancelled'],
    [available(run, [{...artifact, expired: true}]), 'expired'],
    [available(run, [{...artifact, expires_at: '2000-01-01T00:00:00Z'}]), 'expired'],
    [available(run, []), 'unavailable'],
    [available(run, [artifact, artifact]), 'unavailable'],
    [available(run, [{...artifact, workflow_run: {id: 456}}]), 'unavailable'],
    [available(run, [{...artifact, digest: '[click](evil)'}]), 'unavailable'],
  ];
  for (const [result, wanted] of cases) {
    assert.equal(result.state, wanted);
    assert.doesNotMatch(render(run, result), /\/artifacts\//);
  }
  assert.equal(canReplace(render(run, available()), render(run, {state: 'building'})), false);
  assert.equal(canReplace(render(run, available()), render(run, {state: 'expired'})), true);
});

function job(attempt, name = 'Build and test .deb', conclusion = 'success') {
  return {run_id: run.id, run_attempt: attempt, name, head_sha: head, status: 'completed', conclusion};
}

function mockGitHub({p = pr, runs = [run], artifacts = [artifact], comments = [], candidates = [p], live = p,
  jobs = [job(1)], refreshedRuns = runs}) {
  const published = [];
  let reads = 0;
  const pulls = {get: async () => ({data: ++reads === 1 ? p : live}), list: () => candidates};
  let runListings = 0;
  const actions = {getWorkflowRun: async () => ({data: run}), listWorkflowRuns: () => ++runListings === 1 ? runs : refreshedRuns,
    listJobsForWorkflowRun: options => runs.some(r => r.id === options.run_id) && options.filter === 'all' ? jobs : [],
    listWorkflowRunArtifacts: () => artifacts};
  const issues = {listComments: () => comments, createComment: async c => published.push(c),
    updateComment: async c => published.push(c)};
  return {published, github: {rest: {pulls, actions, issues}, paginate: async (method, opts) => method(opts)}};
}
const event = {repo: {owner: 'base', repo: 'repo'}, eventName: 'workflow_run',
  serverUrl: 'https://github.com', payload: {repository: {id: 20}, workflow_run: run}};

test('fork with missing PR number uses unique GitHub association; never executes its artifacts or injected labels', async () => {
  const {github, published} = mockGitHub({artifacts: [artifact, {...artifact, name: '<img src=evil>'}]});
  await publish(github, event, '', 1);
  assert.equal(published.length, 1);
  assert.doesNotMatch(published[0].body, /evil/);
  const ambiguous = mockGitHub({candidates: [pr, {...pr, number: 7}]});
  await publish(ambiguous.github, event, '', 1);
  assert.deepEqual(ambiguous.published, []);
  const moved = mockGitHub({live: {...pr, merge_commit_sha: 'd'.repeat(40)}});
  await publish(moved.github, event, '', 1);
  assert.deepEqual(moved.published, []);
});

test('a late successful event refreshes the latest failure; user comments cannot supply a trusted marker', async () => {
  const {github, published} = mockGitHub({runs: [run, {...run, id: 222, run_number: 23, conclusion: 'failure'}],
    comments: [{id: 44, user: {login: 'fork'}, body: render(run, available())}]});
  await publish(github, event, '', 1);
  assert.equal(published[0].issue_number, 5);
  assert.match(published[0].body, /Build failed/);
  assert.doesNotMatch(published[0].body, /artifacts\/321/);
});

test('new PR SHA, new merge or unavailable SHA retire the old link and keep the original bot comment', async () => {
  for (const p of [{...pr, head: {...pr.head, sha: 'e'.repeat(40)}},
    {...pr, merge_commit_sha: 'f'.repeat(40)}, {...pr, merge_commit_sha: null}]) {
    const {github, published} = mockGitHub({p, comments: [{id: 77, user: {login: 'github-actions[bot]'},
      body: render(run, available())}]});
    await publish(github, event, '', 1);
    assert.equal(published[0].comment_id, 77);
    assert.match(published[0].body, /Waiting for a build/);
    assert.doesNotMatch(published[0].body, /\/artifacts\//);
  }
});

test('same-repo finalizer cannot apply an obsolete attempt result; a fresh success can publish before workflow completion', async () => {
  const p = {...pr, head: {...pr.head, repo: base.repo}};
  const pending = {...run, run_attempt: 2, status: 'in_progress', conclusion: null, head_repository: base.repo};
  const direct = {...event, eventName: 'pull_request', runId: run.id, sha: merge,
    payload: {repository: base.repo, pull_request: p}};
  for (const [attempt, expected] of [[1, /Building and testing/], [2, /Download the .deb/]]) {
    const a2 = {...artifact, id: 322, name: artifact.name.replace('-a1.deb', '-a2.deb')};
    const {github, published} = mockGitHub({p, runs: [pending], jobs: [job(2)], artifacts: [a2, artifact]});
    github.rest.actions.getWorkflowRun = async () => ({data: pending});
    await publish(github, direct, 'success', attempt);
    assert.match(published[0].body, expected);
  }
});

test('build runs do not cancel each other, and reruns replace the actual raw artifact filename after tests', () => {
  const yml = fs.readFileSync(require.resolve('../workflows/build-deb.yml'), 'utf8');
  assert.doesNotMatch(yml, /cancel-in-progress|concurrency:/);
  assert.match(yml, /name: \$\{\{ env.PACKAGE \}\}\s+path: .*\$\{\{ env.PACKAGE \}\}\s+archive: false\s+overwrite: true/);
  assert.ok(yml.indexOf('bash tests/package/boot-test.sh') < yml.indexOf('actions/upload-artifact@'));
  assert.ok(yml.indexOf('bash .github/ci/installed-scan.sh') < yml.indexOf('actions/upload-artifact@'));
});

test('a publisher-only rerun carries the package from the last successful build job', async () => {
  const third = {...run, run_attempt: 3};
  const artifact2 = {...artifact, id: 333, name: artifact.name.replace('-a1.deb', '-a2.deb')};
  const jobs = [job(1), job(2), job(3, 'result / comment')];
  const fixture = mockGitHub({runs: [third], artifacts: [artifact2, artifact], jobs});
  await publish(fixture.github, event, '', 1);
  assert.match(fixture.published[0].body, /artifacts\/333/);
  assert.match(fixture.published[0].body, /-a2\.deb/);
  assert.match(fixture.published[0].body, /Build 22, attempt 3/);

  for (const artifacts of [[artifact], [{...artifact2, expired: true}], [{...artifact2, workflow_run: {id: 456}}]]) {
    const invalid = mockGitHub({runs: [third], artifacts, jobs});
    await publish(invalid.github, event, '', 1);
    assert.doesNotMatch(invalid.published[0].body, /\/artifacts\//);
  }
});

test('a failed, ambiguous or concurrent uploader prevents reuse of an earlier success', async () => {
  const second = {...run, run_attempt: 2};
  for (const jobs of [[job(1), job(2, 'Build and test .deb', 'failure'), job(2, 'result / comment')],
    [job(1), job(1), job(2, 'result / comment')], [job(1), job(2, 'result / comment'), job(3)],
    [job(1)], [{...job(1), run_id: 999}, job(2, 'result / comment')],
    [{...job(1), head_sha: 'f'.repeat(40)}, job(2, 'result / comment')]]) {
    const fixture = mockGitHub({runs: [second], jobs});
    await publish(fixture.github, event, '', 1);
    assert.doesNotMatch(fixture.published[0].body, /\/artifacts\//);
  }
});

test('GitHub copies completed jobs to a publisher retry with new IDs and the original execution times', async () => {
  const third = {...run, run_attempt: 3};
  const second = {...job(2), id: 202, runner_id: 17,
    started_at: '2026-12-04T12:39:19Z', completed_at: '2026-12-04T13:00:19Z'};
  const copy = {...second, id: 303, run_attempt: 3};
  const files = [{...artifact, name: artifact.name.replace('-a1.deb', '-a2.deb')}];
  const retry = updated => mockGitHub({runs: [third], artifacts: files,
    jobs: [job(1), second, job(2, 'result / comment'), job(3, 'building / comment'), updated, job(3, 'result / comment')]});
  const carried = retry(copy);
  await publish(carried.github, event, '', 1);
  assert.match(carried.published[0].body, /-a2\.deb/);
  for (const change of [{runner_id: 19}, {completed_at: '2026-12-04T13:15:05Z'}, {started_at: null}]) {
    const different = retry({...copy, ...change});
    await publish(different.github, event, '', 1);
    assert.doesNotMatch(different.published[0].body, /\/artifacts\//);
  }
});

test('a new run or attempt starting during discovery cannot publish the older download', async () => {
  for (const fresh of [{...run, run_attempt: 2}, {...run, id: 777, run_number: 23}]) {
    const fixture = mockGitHub({refreshedRuns: [{...fresh, status: 'in_progress', conclusion: null}, run]});
    await publish(fixture.github, event, '', 1);
    assert.ok(fixture.published.every(comment => !comment.body.includes('/artifacts/')));
  }
});

test('default-branch PR synchronization invalidates an obsolete fork link before a new build is available', async () => {
  const p = {...pr, head: {...pr.head, sha: 'e'.repeat(40)}};
  const fixture = mockGitHub({p, comments: [{id: 77, user: {login: 'github-actions[bot]'}, body: render(run, available())}]});
  await publish(fixture.github, {...event, eventName: 'pull_request_target',
    payload: {repository: base.repo, pull_request: p}}, '', 1);
  assert.equal(fixture.published.length, 1);
  assert.match(fixture.published[0].body, /Waiting for a build/);
  assert.doesNotMatch(fixture.published[0].body, /\/artifacts\//);
});

test('a newly opened fork PR shows availability while its first build awaits approval', async () => {
  const fixture = mockGitHub({runs: []});
  await publish(fixture.github, {...event, eventName: 'pull_request_target',
    payload: {repository: base.repo, pull_request: pr}}, '', 1);
  assert.equal(fixture.published.length, 1);
  assert.match(fixture.published[0].body, /Waiting for a build/);
  assert.doesNotMatch(fixture.published[0].body, /\/artifacts\//);
});

test('only a publisher-only rerun adds the carried package to the summary of its own attempt', async () => {
  const p = {...pr, head: {...pr.head, repo: base.repo}};
  const current = {...run, head_repository: base.repo, run_attempt: 2};
  const direct = {...event, eventName: 'pull_request', runId: run.id, sha: merge,
    payload: {repository: base.repo, pull_request: p}};
  const check = async (runs, jobs, files, trigger) => {
    const {github} = mockGitHub({p, runs, jobs, artifacts: files});
    github.rest.actions.getWorkflowRun = async () => ({data: trigger});
    return publish(github, direct, 'success', 2);
  };
  const partial = await check([current], [job(1), job(2, 'result / comment')], [artifact], current);
  assert.match(partial, /artifacts\/321/);
  const a2 = {...artifact, name: artifact.name.replace('-a1.deb', '-a2.deb')};
  assert.equal(await check([current], [job(2)], [a2], current), undefined);
  const latest = {...current, id: 456, run_number: 23};
  assert.equal(await check([latest], [{...job(2), run_id: 456}],
    [{...a2, workflow_run: {id: 456}}], current), undefined);
});
