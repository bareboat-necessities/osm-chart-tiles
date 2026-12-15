# Working in osm-chart-tiles

Start with the current source branch, the relevant implementation, its tests and the documentation. Use a shallow, single-branch checkout without tags for routine work.

## Keep release lookups small

- Skip release branches, tags, GitHub Releases and asset inventories during normal development and review. Do not enumerate them for background context.
- Inspect release data only for an explicit release task or to troubleshoot a concrete issue. Identify the question first, then query the relevant ref, run, region, band, tile or asset.
- Filter large responses before they reach the conversation. Use counts, selected fields, checksums and short error excerpts. Keep full catalogs, logs and pack listings out of the context.
- If a lookup produces excessive output or risks exhausting the context window, stop inspecting releases and release branches immediately. Keep a short summary of the evidence already found and return to the source and tests. Resume only with a narrower query needed to answer the outstanding question.
