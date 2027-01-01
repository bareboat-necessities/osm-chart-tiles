// Copyright (c) 2026 Mikhail Grushinskiy
// Decode the same vectors as the C++ reader. Run with: node --test "typescript/test/*.ts"
import assert from 'node:assert/strict';
import { readdirSync, readFileSync } from 'node:fs';
import { test } from 'node:test';
import { bandForScale, catalogFrame, classes, layers, readCatalog, readNames, readSlice, readWaterways } from '../src/osea.ts';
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

test('gives inflate the exact size of a catalog', () => {
  // Sizes around each width of the size field.
  for (const length of [80, 255, 256, 65791, 65792, 200000]) {
    const head = '{"format":7,"schema":7,"coveragePolicy":3,"x":"', text = head + 'x'.repeat(length - head.length - 2) + '"}';
    const frame = new Uint8Array(zstdCompressSync(text, { pledgedSrcSize: length }));
    let asked = 0;
    const exact: typeof inflate = (bytes, size) => (asked = size, inflate(bytes, size));
    assert.equal(readCatalog(frame, exact).format, 7);
    assert.equal(asked, length);
    assert.throws(() => readCatalog(frame, exact, length - 1), /too large/);
    assert.throws(() => readCatalog(frame, () => new Uint8Array(length - 1)), /incomplete/);
  }
  assert.throws(() => readCatalog(new Uint8Array(40), inflate));
});

const number = (n: number): number[] => (n < 128 ? [n] : [(n % 128) | 128, ...number(Math.floor(n / 128))]);
/** An index file from its numbered columns. */
function index(kind: number, columns: [number, number[]][]): Uint8Array {
  const body = Uint8Array.from(columns.flatMap(([tag, data]) => [...number(tag), ...number(data.length), ...data]));
  const packed = zstdCompressSync(body), file = new Uint8Array(20 + packed.length), view = new DataView(file.buffer);
  view.setUint32(0, 0x4945534f, true);
  view.setUint16(4, 7, true);
  view.setUint16(6, kind, true);
  view.setInt32(12, 450000000, true);
  view.setUint32(16, body.length, true);
  file.set(packed, 20);
  return file;
}

test('indexes may grow columns and classes', () => {
  const place: [number, number[]][] = [[3, [3, 78, 101, 119]], [5, [1]], [7, [0]], [9, number(2000)], [11, [0]], [13, [0]], [15, [0]], [17, [0]], [19, [14]]];
  assert.ok(classes.length < 2000);
  // Column numbers that only a chart frame knows are new here.
  for (const id of [10, 12, 40]) {
    const [found] = readNames(index(1, [...place, [id * 2, [1, 2]]]), inflate);
    assert.equal(found!.type, 'osea:Unknown-2000');
    assert.equal(found!.object, 'n7');
    assert.throws(() => readNames(index(1, [...place, [id * 2 + 1, [1, 2]]]), inflate), /newer reader/);
  }
  for (const id of [11, 12, 40]) {
    assert.equal(readWaterways(index(2, [[id * 2, [1, 2]]]), inflate).edges.length, 0);
    assert.throws(() => readWaterways(index(2, [[id * 2 + 1, [1, 2]]]), inflate), /newer reader/);
  }
});

test('counts every row of a waterway index', () => {
  // A small file must not expand into millions of objects.
  const many = 1000001, zeros = (n: number): number[] => new Array<number>(n).fill(0);
  assert.throws(() => readWaterways(index(2, [[5, zeros(many)], [7, zeros(many)]]), inflate), /expanded metadata limit/);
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
