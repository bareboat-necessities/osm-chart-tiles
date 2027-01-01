// Copyright (c) 2026 Mikhail Grushinskiy
import { zstdDecompressSync } from 'node:zlib';
import type { Inflate } from './osea.ts';

/** Zstandard as built into Node. Its dictionary option came with 22.19 and 24.6. */
export const inflate: Inflate = (frame, size, dictionary) =>
  zstdDecompressSync(frame, { maxOutputLength: Math.max(1, size), ...(dictionary && { dictionary }) });
