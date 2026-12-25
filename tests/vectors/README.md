# Format 7 vectors

Small charts and indexes made from the synthetic fixtures in `tests/fixtures`, and the rows every format 7 reader has to decode from them. `tests/vectors.cpp` and `typescript/test/osea.test.ts` check the two readers here. Use the same files to test a reader in another language.

These files stand for charts people already have. Add new ones when the format grows, and never replace an existing file or its rows. `vector-tests tests/vectors --write` writes rows only for a vector that has none.

A row lists the object, its attributes, its source tags and its geometry. Every path starts with its kind: 0 point, 1 line, 2 exterior ring, 3 hole. Coordinates are pairs of longitude and latitude in 1e-7 degree.
