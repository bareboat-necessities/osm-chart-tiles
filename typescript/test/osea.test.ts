// Decode the same vectors as the C++ reader. Run with: node --test "typescript/test/*.ts"
import assert from 'node:assert/strict';
import { readdirSync, readFileSync } from 'node:fs';
import { test } from 'node:test';
import { bandForScale, catalogFrame, layers, readCatalog, readNames, readSlice, readWaterways } from '../src/osea.ts';
import type { Feature, Kind, Path } from '../src/osea.ts';
import { inflate } from '../src/node.ts';
import { zstdCompressSync } from 'node:zlib';

const dir = new URL('../../tests/vectors/', import.meta.url);
const load = (name: string): Uint8Array => readFileSync(new URL(name, dir));
const rows = (name: string): unknown[] =>
  readFileSync(new URL(name + '.jsonl', dir), 'utf8').split('\n').filter(Boolean).map((line) => JSON.parse(line));
const codes: Record<Kind, number> = { point: 0, line: 1, exterior: 2, hole: 3 };
const flat = (paths: Path[]): number[][] => paths.map((p) => [codes[p.kind], ...p.points]);
const describe = (f: Feature): unknown => ({
  id: f.id, type: f.type, attributes: f.attributes, source: f.source, origin: f.provenance, owner: f.ownsSymbol,
  ...(f.anchor && { anchor: f.anchor }), ...(f.links.length && { links: f.links.map((l) => [l.type, l.target]) }),
  ...(f.geometry.length && { paths: flat(f.geometry) }), ...(f.realEdges.length && { edges: flat(f.realEdges) }),
});
const slices = readdirSync(dir).filter((name) => name.endsWith('.osea'));
const bandsOf = (name: string): number[] => (name[1] === '4' ? [4, 5] : [Number(name[1])]);
const detail = 'b4_40000000_517500000.osea';

test('decodes every vector like the C++ reader', () => {
  assert.ok(slices.length >= 5);
  for (const name of slices)
    for (const band of bandsOf(name))
      assert.deepEqual(readSlice(load(name), { band }, inflate).map(describe), rows(`${name.slice(0, -5)}.band${band}`), `${name} band ${band}`);
});

test('queries skip blocks and filter objects', () => {
  const all = readSlice(load(detail), { band: 5 }, inflate);
  assert.equal(all.length, all.filter((f) => f.scaleMinimum >= 0).length);
  let opened = 0;
  const counted: typeof inflate = (...args) => (++opened, inflate(...args));
  const live = readSlice(load(detail), { band: 5, layers: ['live'], surfaces: false }, counted);
  assert.ok(live.length > 0 && live.every((f) => f.type === 'osea:LiveData'));
  const narrow = opened;
  opened = 0;
  readSlice(load(detail), { band: 5 }, counted);
  assert.ok(narrow < opened);
  const coarse = readSlice(load(detail), { band: 5, scale: 20000, inspection: false }, inflate);
  assert.ok(coarse.length < all.length && coarse.every((f) => !f.scaleMinimum || f.scaleMinimum >= 20000));
  assert.ok(coarse.every((f) => f.provenance === null));
  assert.equal(readSlice(load(detail), { band: 5, bounds: [-10, -10, -9, -9] }, inflate).length, 0);
  assert.throws(() => readSlice(load(detail), { band: 5, layers: ['nonsense'] }, inflate));
  assert.deepEqual([3000000, 1000000, 300000, 80000, 22000].map(bandForScale), [1, 2, 3, 4, 5]);
  assert.equal(layers.length, 16);
});

test('reads both indexes', () => {
  const places = readNames(load('n45-e0.names'), inflate);
  assert.deepEqual(places, rows('n45-e0.names'));
  const graph = readWaterways(load('n45-e0.waterways'), inflate);
  assert.deepEqual([{ nodes: graph.nodes.length, edges: graph.edges.length }], rows('n45-e0.waterways'));
  for (const edge of graph.edges) {
    assert.deepEqual(edge.points.slice(0, 2), graph.nodes[edge.from]);
    assert.deepEqual(edge.points.slice(-2), graph.nodes[edge.to]);
  }
});

test('reads a sealed catalog with and without a signature', () => {
  const text = JSON.stringify({ format: 7, schema: 7, coveragePolicy: 3, tiles: [] });
  const frame = zstdCompressSync(text), signed = new Uint8Array(frame.length + 112);
  signed.set(frame);
  signed.set([0x5e, 0x2a, 0x4d, 0x18, 104], frame.length);
  assert.equal(catalogFrame(signed).length, frame.length);
  for (const file of [frame, signed]) assert.equal(readCatalog(file, inflate).format, 7);
});

test('rejects damaged files', () => {
  const good = load(detail);
  let failed = 0;
  for (let i = 0; i < good.length; i += 7) {
    const bad = Uint8Array.from(good);
    bad[i]! ^= 0x55;
    try {
      readSlice(bad, { band: 5 }, inflate);
    } catch (error) {
      assert.ok(error instanceof Error);
      ++failed;
    }
  }
  // The header bounds are not covered by a checksum here. The catalog digest covers them.
  assert.ok(failed > good.length / 7 * 0.95);
  for (const size of [0, 10, 63, 100, good.length - 1]) assert.throws(() => readSlice(good.subarray(0, size), { band: 5 }, inflate));
  assert.throws(() => readSlice(good, { band: 3 }, inflate));
});
