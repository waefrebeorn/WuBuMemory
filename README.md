# WuBuMemory — the Memory module of the WuBu AGI

**Clean-room C11 memory engine slermed from Supermemory's behaviour and public API.** Facts, profiles, hybrid recall, memory graph, connectors scaffold. Own algorithms, zero third-party.

WuBuMemory is the Memory module of the WuBu AGI — the fact engine behind the Body (`wubuos`), Brain (`wubuwizard`), and Compiler (`wubunos`).

## Slerm provenance

- **Inspiration:** [supermemoryai/supermemory](https://github.com/supermemoryai/supermemory) — memory and context engine.
- **Reference surface:** public README/docs/quickstart and the published v5 OpenAPI contract at `https://api.supermemory.ai/v5/openapi`.
- **Clean-room claim:** behaviour and public API were the reference. No source from Supermemory was copied, linked, or derived; every algorithm in this repo is written from the published behaviour and public interface only.
- **License:** WaefreBeorn Umbrella License v3.0. Supermemory's own license is not adopted.

## Public behaviour slermed

- Namespace-scoped ingest: documents, conversations, `taskType: memory|superrag`, `dreaming: dynamic|instant`, `supportingContext`, metadata, group, date.
- Document lifecycle: `unknown|queued|extracting|chunking|embedding|indexing|done|failed`, append by reused ID preserving history.
- Recall: `chunks`, `memories`, `hybrid` search with related parents/children edges (`updates|extends|derives`), similarity 0-1, `isLatest`, `isInference`.
- Profile: static durable facts, dynamic evolving context, custom buckets with filter.
- Memory graph: documents and memories as nodes/edges, cursor paging.
- Namespaces/connectors scaffold surface.

## Honest claims

Supermemory's published benchmark claims — LongMemEval, LoCoMo, ConvoMem, 95% Recall@15, 99.4% context reduction — are **their claims, not ours**. This repo re-derives its own gates; no benchmark number is quoted as achieved until measured here.

## Build and test

```bash
make
make test
```
