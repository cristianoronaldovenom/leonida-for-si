# Frame preparation scheduling

The live landing, upload and descriptor worker pools now claim small bounded ranges instead of performing one atomic read-modify-write per work item in every large batch. The grain scales with batch size and available configured workers and remains between one and eight. Small batches retain fine-grained scheduling. Work stays dynamically assigned; there is no static per-core partition. A caught panic cancels unstarted work and the caller still joins active helpers before releasing borrowed data. Tests check exact-once coverage, boundary behavior and bounded grain.

The production build now separates parent tracked-file cleanliness from the pinned upstream checkout: the upstream revision and cleanliness are checked independently before and after building, and the parent commit and tracked files are verified at both points. The previous CI failure occurred before compilation at the parent clean-source check; this correction needs fresh validation, and reports changed paths if it still fails.

This is a runtime CPU scheduling optimization for frame preparation, not a claim of higher displayed FPS. Chunking may increase tail latency on heterogeneous workloads; physical GPU profiling must measure the tradeoff.
