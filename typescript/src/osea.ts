// Copyright (c) 2026 Mikhail Grushinskiy
// Reader for OSEA 7 chart slices and index files. It has no dependencies and
// runs in browsers, workers and Node. The caller supplies Zstandard, because
// platforms differ in how they provide it. See docs/format.md.
import { frameDictionary } from './dictionary.ts';
import { associations, attributes, classes, classLayers, layers, sources, values } from './vocabulary.ts';

export { associations, attributes, classes, classLayers, layers, sources };

/** Decompress one frame into exactly `size` bytes. */
export type Inflate = (frame: Uint8Array, size: number, dictionary?: Uint8Array) => Uint8Array;
export type Value = null | boolean | number | string | Value[] | { [key: string]: Value };
/** Interleaved longitude and latitude in 1e-7 degree. */
export type Positions = number[];
export type Kind = 'point' | 'line' | 'exterior' | 'hole';
export interface Path { kind: Kind; points: Positions }
export interface Feature {
  id: string;
  type: string;
  /** Index in `classes`, 0 for a class spelled out in the file or newer than this reader. */
  code: number;
  scaleMinimum: number;
  attributes: Record<string, Value>;
  /** Original source tags, never interpreted. */
  source: Record<string, string>;
  links: { type: string; target: string }[];
  geometry: Path[];
  realEdges: Path[];
  ownsSymbol: boolean;
  anchor?: [number, number];
  /** Seconds since 1970, or null when the source states no date. */
  provenance: number | null;
}
export interface Query {
  /** Scale band 1 to 5. Bands 4 and 5 share a slice. */
  band: number;
  /** West, south, east, north in degrees. West may exceed east at the antimeridian. */
  bounds?: [number, number, number, number];
  /** Leave out objects whose smallest scale is larger than this denominator. */
  scale?: number;
  /** Layer names. All layers by default. */
  layers?: readonly string[];
  surfaces?: boolean;
  features?: boolean;
  /** Also decode the tags and dates that only an object query needs. */
  inspection?: boolean;
}

const limits = { slice: 128 * 2 ** 20, block: 8 << 20, surface: 16 << 20, blocks: 16384, items: 1000000, vertices: 4000000 };
/** Lower scale limits of the five bands. */
const floors = [2000000, 700000, 200000, 65000, 0];
const surfaceGrids = [1000, 250, 100, 10, 10];
const pointGrid = 10;
const kinds: readonly Kind[] = ['point', 'line', 'exterior', 'hole'];
const utf8 = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
let trained: Uint8Array | undefined;

function check(ok: unknown, message: string): asserts ok {
  if (!ok) throw new Error(message);
}
function dictionary(): Uint8Array {
  return trained ??= Uint8Array.from(atob(frameDictionary), (c) => c.charCodeAt(0));
}
const unzigzag = (n: number): number => (n % 2 ? -(n + 1) / 2 : n / 2);
const cell = (value: number, grid: number): number => Math.floor((value + Math.floor(grid / 2)) / grid);

class Stream {
  at = 0;
  readonly data: Uint8Array;
  constructor(data: Uint8Array) { this.data = data; }
  get done(): boolean { return this.at === this.data.length; }
  byte(): number {
    check(this.at < this.data.length, 'short column');
    return this.data[this.at++]!;
  }
  number(limit = 0xffffffff): number {
    let value = 0;
    for (let place = 1, first = true; ; place *= 128, first = false) {
      const byte = this.byte();
      value += (byte & 127) * place;
      check(value <= limit && Number.isSafeInteger(value), 'invalid number');
      if (byte < 128) {
        check(first || byte, 'invalid number');
        return value;
      }
    }
  }
  delta(limit = 0xffffffff): number { return unzigzag(this.number(limit)); }
  take(size: number): Uint8Array {
    check(size <= this.data.length - this.at, 'short column');
    return this.data.subarray(this.at, (this.at += size));
  }
}

const column = {
  strings: 1, identities: 2, numbers: 3, classes: 4, flags: 5, anchors: 6,
  attributeCounts: 7, attributeKeys: 8, attributeValues: 9,
  tagCounts: 10, tagKeys: 11, tagValues: 12, links: 13,
  pathHeads: 14, runs: 15, deltaX: 16, deltaY: 17, deltaBits: 18, keepMask: 19, times: 20,
} as const;

class Columns {
  private readonly streams: Stream[] = [];
  readonly strings: string[] = [];
  private budget = limits.items;
  constructor(bytes: Uint8Array, count = 20) {
    for (let i = 0; i <= count; ++i) this.streams.push(new Stream(bytes.subarray(0, 0)));
    const input = new Stream(bytes);
    for (let last = 0; !input.done; ) {
      const tag = input.number(), id = Math.floor(tag / 2);
      check(id > last, 'misordered column');
      last = id;
      const body = input.take(input.number());
      if (id <= count) this.streams[id] = new Stream(body);
      else check(!(tag % 2), 'column needs a newer reader');
    }
    const strings = this.at(column.strings);
    while (!strings.done) {
      this.spend(1);
      this.strings.push(utf8.decode(strings.take(strings.number())));
    }
  }
  at(id: number): Stream { return this.streams[id]!; }
  /** Every expanded item counts, so a small frame cannot fill memory. */
  spend(items: number): number {
    check(items <= this.budget, 'expanded metadata limit');
    this.budget -= items;
    return items;
  }
  text(index: number): string {
    check(index < this.strings.length, 'bad string reference');
    return this.strings[index]!;
  }
  finish(): void { check(this.streams.every((s) => s.done), 'trailing column data'); }
  /** The name is empty when a newer producer uses a number this reader does not know. */
  symbol(input: Stream, table: readonly string[]): { name: string; code: number } {
    const code = input.number();
    if (code) return { name: table[code] ?? '', code };
    const name = this.text(input.number());
    check(name, 'empty name');
    return { name, code: Math.max(0, table.indexOf(name)) };
  }
  value(depth = 0): Value {
    check(depth < 32, 'value too deep');
    this.spend(1);
    const input = this.at(column.attributeValues);
    const head = input.number(Number.MAX_SAFE_INTEGER), n = Math.floor(head / 8);
    switch (head % 8) {
      case 0: // unsigned
        return n;
      case 1: // negative
        return -1 - n;
      case 2: // string
        return this.text(n);
      case 3: // array
        return Array.from({ length: this.spend(n) }, () => this.value(depth + 1));
      case 4: // object
        {
        const fields: Record<string, Value> = {};
        for (let i = this.spend(n); i; --i) this.field(fields, input, depth + 1);
        return fields;
      }
      case 5: // simple
       
        check(n < 3, 'invalid value');
        return n === 2 ? null : n === 1;
      case 6: // double
        {
        check(!n, 'invalid value');
        const raw = input.take(8), v = new DataView(raw.buffer, raw.byteOffset, 8).getFloat64(0, true);
        check(Number.isFinite(v), 'invalid value');
        return v;
      }
      default: // decimal
        check(n < 16, 'invalid decimal');
        return input.delta(Number.MAX_SAFE_INTEGER) / 10 ** n;
    }
  }
  field(fields: Record<string, Value>, keys: Stream, depth: number): void {
    const { name } = this.symbol(keys, attributes), item = this.value(depth);
    if (name) put(fields, name, item);
  }
  tags(source: Record<string, string>): void {
    const keys = this.at(column.tagKeys), items = this.at(column.tagValues);
    for (let n = this.spend(this.at(column.tagCounts).number()); n; --n) {
      const { name } = this.symbol(keys, sources), code = items.number(), i = Math.floor(code / 2);
      const known = Object.hasOwn(values, name) ? values[name]! : [];
      const text = code % 2 ? this.text(i) : known[i - 1];
      if (name && text !== undefined) put(source, name, text);
    }
  }
}
function put<T>(target: Record<string, T>, key: string, value: T): void {
  check(!Object.hasOwn(target, key), 'duplicate key');
  // Plain assignment to __proto__ would change the prototype instead.
  Object.defineProperty(target, key, { value, enumerable: true, configurable: true, writable: true });
}

class Coordinates {
  readonly literals: number[] = [];
  private readonly columns: Columns;
  private readonly grid: number;
  private readonly shore: readonly number[];
  private x: number;
  private y: number;
  private left = limits.vertices;
  private readonly next = [0, 0];
  private held = 0;
  private bits = 0;
  constructor(columns: Columns, west: number, south: number, grid: number, shore: readonly number[]) {
    this.columns = columns;
    this.x = west;
    this.y = south;
    this.grid = grid;
    this.shore = shore;
  }
  private step(id: number): number {
    const code = this.columns.at(id).byte();
    if (code < 16) return unzigzag(code);
    const extra = (code >> 3) - 1, packed = this.columns.at(column.deltaBits);
    while (this.bits < extra) {
      this.held += packed.byte() * 2 ** this.bits;
      this.bits += 8;
    }
    const size = 2 ** extra, low = this.held % size;
    this.held = (this.held - low) / size;
    this.bits -= extra;
    return unzigzag(((code & 7) | 8) * size + low);
  }
  private literal(out: Positions, grid: number): void {
    this.x = (cell(this.x, grid) + this.step(column.deltaX)) * grid;
    this.y = (cell(this.y, grid) + this.step(column.deltaY)) * grid;
    check(Math.abs(this.x) <= 1800000000 && Math.abs(this.y) <= 900000000, 'invalid coordinate');
    this.literals.push(this.x, this.y);
    out.push(this.x, this.y);
  }
  paths(edges: boolean): Path[] {
    const heads = this.columns.at(column.pathHeads), runs = this.columns.at(column.runs);
    const result: Path[] = [];
    let exterior = false;
    for (let count = this.columns.spend(heads.number()); count; --count) {
      const tag = heads.number(), kind = tag % 4, n = Math.floor(tag / 8), ring = kind >= 2;
      check(n < this.left && (!edges || kind === 1) && (kind !== 3 || exterior) &&
        (kind === 0 ? n === 1 : n >= (ring ? 3 : 2)), 'invalid path');
      this.left -= n + (ring ? 1 : 0);
      exterior = ring;
      const grid = Math.floor(tag / 4) % 2 ? 1 : kind === 0 ? pointGrid : this.grid;
      const points: Positions = [];
      result.push({ kind: kinds[kind]!, points });
      if (kind === 0) {
        this.literal(points, grid);
        continue;
      }
      while (points.length < 2 * n) {
        const room = n - points.length / 2, held = runs.number(room);
        for (let i = held; i < room; ++i) this.literal(points, grid);
        if (!held) break;
        const code = runs.number(), run = Math.floor(code / 4), reverse = code % 2, shared = code & 2 ? 1 : 0;
        const pool = shared ? this.shore : this.literals, at = this.next[shared]! + runs.delta();
        check(at >= 0 && 2 * at < pool.length && run >= 1 && run <= held &&
          run <= (reverse ? at + 1 : pool.length / 2 - at), 'bad vertex run');
        for (let i = 0; i < run; ++i) {
          const from = 2 * (reverse ? at - i : at + i);
          points.push(pool[from]!, pool[from + 1]!);
        }
        this.next[shared] = reverse ? at - run : at + run;
        this.x = points[points.length - 2]!;
        this.y = points[points.length - 1]!;
      }
      if (ring) points.push(points[0]!, points[1]!);
    }
    return result;
  }
  finish(): void { check(!this.held, 'trailing column data'); }
}

interface Block {
  count: number; scale: number; local: number; layers: number; bounds: number[];
  core: number; coreRaw: number; info: number; infoRaw: number;
}
interface Context { block: Block; scale: number; origin: [number, number]; grid: number; approach: boolean; shore: number[] | null }

function decodeCore(bytes: Uint8Array, context: Context): Feature[] {
  const c = new Columns(bytes), { block } = context, surface = !block.scale;
  const previous = [0, 0, 0], identities: { kind: number; number: number }[] = [], features: Feature[] = [];
  const spelled = (kind: number, n: number, suffix: string): string => 'nwr'[kind]! + n + suffix;
  for (let i = c.spend(block.count); i; --i) {
    let { name: type, code } = c.symbol(c.at(column.classes), classes);
    // It may be a hazard, so the client has to decide what to do with it.
    if (!type) [type, code] = [`osea:Unknown-${code}`, 0];
    const head = c.at(column.identities).number(), kind = head % 4, form = Math.floor(head / 4);
    let number = 0, id: string;
    if (kind === 3) id = c.text(form);
    else {
      number = previous[kind]! += c.at(column.numbers).delta(Number.MAX_SAFE_INTEGER);
      check(number >= 0, 'invalid OSM identity');
      id = spelled(kind, number, form === 0 ? '/' + type : form === 1 ? '' : c.text(form - 2));
    }
    identities.push({ kind, number });
    features.push({ id, type, code, scaleMinimum: context.scale, attributes: {}, source: {}, links: [],
      geometry: [], realEdges: [], ownsSymbol: false, provenance: null });
  }
  const coordinates = new Coordinates(c, ...context.origin, context.grid, surface ? [] : context.shore ?? []);
  features.forEach((f, row) => {
    if (!surface) f.attributes.scaleMinimum = context.scale;
    for (let n = c.spend(c.at(column.attributeCounts).number()); n; --n) c.field(f.attributes, c.at(column.attributeKeys), 0);
    c.tags(f.source);
    const links = c.at(column.links);
    for (let n = c.spend(links.number()); n; --n) {
      const { name: type } = c.symbol(links, associations), local = links.number();
      let target: string;
      if (local) {
        check(local <= features.length, 'bad link');
        target = features[local - 1]!.id;
      } else {
        const head = links.number(), kind = head % 4, form = Math.floor(head / 4);
        if (kind === 3) target = c.text(form);
        else {
          check(form, 'bad link');
          const number = identities[row]!.number + links.delta(Number.MAX_SAFE_INTEGER);
          check(number >= 0, 'invalid OSM identity');
          target = spelled(kind, number, form === 1 ? '' : c.text(form - 2));
        }
      }
      if (type) f.links.push({ type, target });
    }
    f.geometry = coordinates.paths(false);
    f.realEdges = coordinates.paths(true);
    const flags = c.at(column.flags).number(), anchor = Math.floor(flags / 2);
    check(anchor < 3 && (!anchor || f.geometry.length), 'unsupported row flags');
    f.ownsSymbol = flags % 2 === 1;
    if (anchor) {
      const [x, y] = f.geometry[0]!.points as [number, number];
      const moved = (v: number): number => (cell(v, pointGrid) + c.at(column.anchors).delta()) * pointGrid;
      f.anchor = anchor === 1 ? [x, y] : [moved(x), moved(y)];
    }
  });
  const mask = c.at(column.keepMask).take(c.at(column.keepMask).data.length);
  check(surface || !mask.length, 'unexpected shoreline mask');
  if (surface && context.shore) for (const n of coordinates.literals) context.shore.push(n);
  applyApproach(mask, features, context.approach);
  coordinates.finish();
  c.finish();
  return features;
}
/** Approach charts drop shoreline vertices that only Harbor charts show. */
function applyApproach(mask: Uint8Array, features: Feature[], apply: boolean): void {
  if (!mask.length) return;
  let index = 0;
  for (const f of features)
    for (const path of [...f.geometry, ...f.realEdges]) {
      const kept: Positions = [], v = path.points;
      for (let i = 0; i < v.length; i += 2, ++index) {
        check(index >> 3 < mask.length, 'short shoreline mask');
        const keep = (mask[index >> 3]! >> (index & 7)) & 1;
        check(keep || (i && i + 2 < v.length), 'missing shoreline endpoint');
        if (keep) kept.push(v[i]!, v[i + 1]!);
      }
      check(kept.length >= (path.kind === 'point' ? 2 : path.kind === 'line' ? 4 : 8), 'collapsed shoreline');
      if (apply) path.points = kept;
    }
  check(mask.length === (index + 7) >> 3 && (!(index & 7) || !(mask[mask.length - 1]! >> (index & 7))), 'invalid shoreline mask');
}
function decodeInspection(bytes: Uint8Array, features: Feature[]): void {
  const c = new Columns(bytes);
  let time = 0;
  for (const f of features) {
    c.tags(f.source);
    const n = c.at(column.times).number(Number.MAX_SAFE_INTEGER);
    if (n) {
      time += unzigzag(n - 1);
      check(time >= 0 && time <= 0xffffffff, 'invalid timestamp');
      f.provenance = time;
    }
  }
  c.finish();
}

/** The band of a chart at one scale denominator. */
export const bandForScale = (scale: number): number => floors.findIndex((floor) => scale > floor) + 1 || 5;
const layerMask = (names: readonly string[]): number => names.reduce((mask, name) => {
  const i = layers.indexOf(name);
  check(i >= 0, `unknown layer ${name}`);
  return mask | (1 << i);
}, 0);
type Box = readonly [number, number, number, number];
const overlaps = (a: Box, b: Box): boolean => a[0] <= b[2] && a[1] <= b[3] && b[0] <= a[2] && b[1] <= a[3];
/** Split a query at the antimeridian and repeat it for extents that pass 180 degrees. */
function windows([w, s, e, n]: Box): Box[] {
  const parts: Box[] = w <= e ? [[w, s, e, n]] : [[w, s, 180, n], [-180, s, e, n]];
  return parts.flatMap((b) => [0, -360, 360].map((turn): Box => [b[0] + turn, b[1], b[2] + turn, b[3]]));
}
function extent(f: Feature, tile: Box): Box {
  let [w, s, e, n] = [180, 90, -180, -90];
  for (const { points } of f.geometry)
    for (let i = 0; i < points.length; i += 2) {
      const x = points[i]! / 1e7, y = points[i + 1]! / 1e7;
      w = Math.min(w, x); e = Math.max(e, x); s = Math.min(s, y); n = Math.max(n, y);
    }
  check(f.geometry.length && w >= tile[0] && s >= tile[1] && e <= tile[2] && n <= tile[3], 'geometry exceeds tile');
  if (!f.anchor) return [w, s, e, n];
  let reach = 0.12; // nautical miles
  if (f.type.startsWith('Light')) {
    reach = 1;
    for (const [key, text] of Object.entries(f.source))
      if (key.startsWith('seamark:light:') && key.endsWith(':range') && /^\d+(\.\d+)?$/.test(text)) reach = Math.max(reach, Number(text));
  }
  const dy = reach / 60, dx = dy / Math.max(0.1, Math.cos(f.anchor[1] / 1e7 * Math.PI / 180));
  return [w - dx, s - dy, e + dx, n + dy];
}

/** Decode the objects of one slice that a query selects. */
export function readSlice(slice: Uint8Array, query: Query, inflate: Inflate): Feature[] {
  check(slice.length >= 64 && slice.length <= limits.slice, 'tile length exceeds bounds');
  const view = new DataView(slice.buffer, slice.byteOffset, slice.byteLength);
  const flags = view.getUint16(6, true), shared = flags >= 256, views = flags % 256, { band } = query;
  check(view.getUint32(0, true) === 0x4145534f && view.getUint16(4, true) === 7 && band >= 1 && band <= 5 &&
    views === (band < 4 ? 1 << (band - 1) : 24) && (flags & ~0x11f) === 0, 'invalid OSEA 7 view');
  const sides = [8, 12, 16, 20].map((at) => view.getInt32(at, true)), tile = sides.map((n) => n / 1e7) as unknown as Box;
  const count = view.getUint32(24, true), packed = view.getUint32(28, true), raw = view.getUint32(32, true);
  check(count && count <= limits.blocks && raw <= 60 * count && packed <= slice.length - 36, 'block count exceeds bounds');
  const open = (at: number, size: number, length: number): Uint8Array => {
    const bytes = inflate(slice.subarray(at, at + size), length, dictionary());
    check(bytes.length === length, 'incomplete frame');
    return bytes;
  };
  const directory = new Stream(open(36, packed, raw));
  const row = (read: (i: number) => number): number[] => Array.from({ length: count }, (_, i) => read(i));
  const plain = () => directory.number();
  const [counts, scales, locals, masks] = [row(plain), row(plain), row(plain), row(plain)] as [number[], number[], number[], number[]];
  const bounds = sides.map((side) => row(() => side + directory.delta()));
  const [core, coreRaw, info, infoRaw] = [row(plain), row(plain), row(plain), row(plain)] as [number[], number[], number[], number[]];
  check(directory.done, 'trailing directory data');
  const areas = windows(query.bounds ?? [-180, -90, 180, 90]);
  const wantedLayers = query.layers ? layerMask(query.layers) : 0xffffffff;
  const shore: number[] = [], result: Feature[] = [];
  let at = 36 + packed;
  for (let i = 0; i < count; ++i) {
    const block: Block = { count: counts[i]!, scale: scales[i]!, local: scales[i]! - locals[i]!, layers: masks[i]!,
      bounds: bounds.map((side) => side[i]!), core: core[i]!, coreRaw: coreRaw[i]!, info: info[i]!, infoRaw: infoRaw[i]! };
    const surface = i === 0, start = at;
    check(block.count && block.layers && surface === !block.scale && (surface || block.local > 0) && block.core && block.info &&
      block.coreRaw + block.infoRaw <= (surface ? limits.surface : limits.block), 'bad view directory');
    at += block.core + block.info;
    check(at <= slice.length, 'invalid frame extent');
    // A block for finer scales only does not belong to the Approach view.
    if (band === 4 && !surface && block.scale <= floors[3]!) continue;
    const scale = band >= 4 && block.local >= floors[band - 2]! ? block.local : surface ? 0 : block.scale;
    const box = block.bounds.map((n) => n / 1e7) as unknown as Box;
    const wanted = areas.some((a) => overlaps(box, a)) && (block.layers & wantedLayers) !== 0 &&
      (surface ? query.surfaces !== false : query.features !== false && (query.scale ?? 0) <= scale);
    if (!wanted && !(surface && shared && query.features !== false && wantedLayers)) continue;
    const features = decodeCore(open(start, block.core, block.coreRaw), { block, scale, origin: [sides[0]!, sides[1]!],
      grid: surfaceGrids[band - 1]!, approach: band === 4, shore: shared || surface ? shore : null });
    if (!wanted) continue;
    if (query.inspection !== false) decodeInspection(open(start + block.core, block.info, block.infoRaw), features);
    for (const f of features)
      if (((f.code ? 1 << classLayers[f.code]! : block.layers) & wantedLayers) !== 0 &&
          areas.some((a) => overlaps(extent(f, tile), a))) result.push(f);
  }
  check(at === slice.length, 'inconsistent tile length');
  return result;
}

export interface Place { names: string[]; type: string; position: [number, number]; scale: number; object: string }
export interface Waterways {
  nodes: [number, number][];
  traits: { type: string; name: string; lock: boolean; closed: boolean;
    /** Largest draught, beam, height and length in centimetres, 0 when unknown. */
    limits: [number, number, number, number] }[];
  edges: { from: number; to: number; traits: number; points: Positions }[];
}
function openIndex(file: Uint8Array, kind: number, columns: number, inflate: Inflate): { c: Columns; west: number; south: number } {
  check(file.length > 20, 'short index');
  const view = new DataView(file.buffer, file.byteOffset, file.byteLength), size = view.getUint32(16, true);
  check(view.getUint32(0, true) === 0x4945534f && view.getUint16(4, true) === 7 && view.getUint16(6, true) === kind && size <= limits.surface,
    'invalid OSEA 7 index');
  const bytes = inflate(file.subarray(20), size);
  check(bytes.length === size, 'incomplete frame');
  return { c: new Columns(bytes, columns), west: view.getInt32(8, true), south: view.getInt32(12, true) };
}
/** Read the named places of one 15 degree square. */
export function readNames(file: Uint8Array, inflate: Inflate): Place[] {
  const { c, west, south } = openIndex(file, 1, 9, inflate);
  const [counts, names, types, xs, ys, scales, forms, numbers] = [2, 3, 4, 5, 6, 7, 8, 9].map((i) => c.at(i)) as Stream[] & { length: 8 };
  const places: Place[] = [], ids = [0, 0, 0];
  let [x, y, expected] = [west / 10, south / 10, 0];
  while (!counts!.done) {
    const list: string[] = [];
    for (let n = c.spend(counts!.number(64)); n; --n) {
      const i = expected + names!.delta();
      check(i >= 0, 'bad string reference');
      list.push(c.text(i));
      expected = i + 1;
    }
    check(list.length, 'place without a name');
    const known = c.symbol(types!, classes), type = known.name || `osea:Unknown-${known.code}`;
    x += xs!.delta();
    y += ys!.delta();
    const scale = scales!.number(), kind = forms!.number(3);
    places.push({ names: list, type, position: [x * 10, y * 10], scale,
      object: kind < 3 ? 'nwr'[kind]! + (ids[kind]! += numbers!.delta(Number.MAX_SAFE_INTEGER)) : '' });
  }
  c.finish();
  return places;
}
/** Read the waterway graph of one 15 degree square. */
export function readWaterways(file: Uint8Array, inflate: Inflate): Waterways {
  const { c, west, south } = openIndex(file, 2, 10, inflate);
  const [nodeX, nodeY, rows, from, to, edgeTraits, sizes, xs, ys] = [2, 3, 4, 5, 6, 7, 8, 9, 10].map((i) => c.at(i)) as Stream[] & { length: 9 };
  const result: Waterways = { nodes: [], traits: [], edges: [] };
  while (!rows!.done) {
    c.spend(1);
    const type = c.symbol(rows!, classes).name, name = rows!.number(), flags = rows!.number();
    result.traits.push({ type, name: name ? c.text(name - 1) : '', lock: flags % 2 === 1, closed: (flags & 2) !== 0,
      limits: [rows!.number(), rows!.number(), rows!.number(), rows!.number()] });
  }
  for (let x = west / 10, y = south / 10; !nodeX!.done; ) {
    c.spend(1);
    result.nodes.push([(x += nodeX!.delta()) * 10, (y += nodeY!.delta()) * 10]);
  }
  for (let node = 0; !from!.done; ) {
    c.spend(1);
    node += from!.delta();
    const end = node + to!.delta(), a = result.nodes[node], b = result.nodes[end], traits = edgeTraits!.number();
    check(a && b && traits < result.traits.length, 'bad waterway node');
    const points: Positions = [...a];
    let [x, y] = [a[0] / 10, a[1] / 10];
    for (let n = c.spend(sizes!.number()); n; --n) points.push((x += xs!.delta()) * 10, (y += ys!.delta()) * 10);
    points.push(...b);
    result.edges.push({ from: node, to: end, traits, points });
  }
  c.finish();
  return result;
}

/** Remove the signature and other skippable frames behind a sealed catalog. */
export function catalogFrame(file: Uint8Array): Uint8Array {
  const view = new DataView(file.buffer, file.byteOffset, file.byteLength);
  const tail = file.length - 112;
  return tail > 0 && view.getUint32(tail, true) === 0x184d2a5e && view.getUint32(tail + 4, true) === 104 ? file.subarray(0, tail) : file;
}
/** The decoded size that a Zstandard frame states in its header. */
function frameSize(frame: Uint8Array): number {
  check(frame.length > 18, 'short frame');
  const view = new DataView(frame.buffer, frame.byteOffset, frame.byteLength), descriptor = frame[4]!;
  const single = (descriptor >> 5) & 1, width = descriptor >> 6;
  check(view.getUint32(0, true) === 0xfd2fb528 && (width || single), 'frame without a size');
  const at = 6 - single + [0, 1, 2, 4][descriptor & 3]!;
  return width === 0 ? frame[at]! : width === 1 ? view.getUint16(at, true) + 256
    : width === 2 ? view.getUint32(at, true) : Number(view.getBigUint64(at, true));
}
/** Read `charts.json.zst`. A catalog of more than `limit` bytes is refused before it is decoded. */
export function readCatalog(file: Uint8Array, inflate: Inflate, limit = 64 << 20): Record<string, Value> {
  const frame = catalogFrame(file), size = frameSize(frame);
  check(size <= limit, 'catalog is too large');
  const bytes = inflate(frame, size);
  check(bytes.length === size, 'incomplete frame');
  const catalog = JSON.parse(utf8.decode(bytes)) as Record<string, Value>;
  check(catalog.format === 7 && catalog.schema === 7 && catalog.coveragePolicy === 3, 'unsupported scale catalog');
  return catalog;
}
