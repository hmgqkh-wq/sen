# A840 FORGE — Learning Lab

This branch isolates experiment selection and evidence validation from the Turnip driver. Nothing here is loaded into the driver or changes runtime behavior.

## Research design

1. Deterministic screening of 32 combinations across five currently controllable binary factors. Test one-factor effects first, then interactions.
2. Preserve separate evidence tiers: static checks, compiler measurements, and physical-device measurements.
3. Use a Gaussian-process surrogate with an upper-confidence-bound acquisition rule to rank the next experiment from matched device pairs.
4. Require a conservative evidence gate before a candidate is ready for review: at least five distinct paired windows on the same device/workload/environment, visual validation, zero crashes, median frame-p95 improvement of at least 3%, positive one-sided 90% bootstrap lower bound, and no more than 2% worst-pair regression in frame-p50 or GPU-p95.
5. No automatic promotion. Passing the gate means READY_FOR_HUMAN_REVIEW only.

The thresholds are initial engineering policy, not universal statistical guarantees. They can be adjusted when controlled evidence accumulates.

## Evidence discipline

- static: source audits and invariants.
- compiler: NIR tests, shader corpus, instruction/register/code-size metrics.
- device: matched measurements from a physical Adreno 840.

Static/compiler observations never train the FPS model. Host replay or software rendering is not an Adreno benchmark. Device records must include exact driver hashes, workload/device/environment fingerprints, controlled pairing, and passing visual validation.

## Ledger

The learner reads newline-delimited JSON. See measurement.schema.json and measurement.template.json. Every device record contains a unique pair ID, baseline/candidate metrics, build hashes, candidate configuration, visual-validation status and crash count. Different games, scenes, resolutions, refresh rates or settings must not be mixed.

## Blood — scope frozen

Blood is retained as a **small, test-only policy guard**. Its only responsibility is to model-check the promotion gate:
- no promotion before at least five matched device pairs, passing visual validation and zero crashes;
- candidate status becomes eligible for human review only after that evidence is complete;
- actual promotion requires a separate human approval;
- an intentionally unsafe automatic-promotion mutant must be detected by the model checker.

The pinned CI job runs only this policy model. There is no Blood dependency in Mesa/Turnip, no runtime code, and no GPU-path instrumentation. The scope is frozen: no additional Blood features, tooling or abstractions will be added unless the promotion policy itself changes. The implementation remains deliberately small and pinned to Blood v0.0.28; the language is pre-alpha.


## Run

    python3 -m unittest discover -s performance/a840-forge/learning -p 'test_*.py' -v
    python3 performance/a840-forge/learning/learner.py plan --output /tmp/a840-plan.json

The CI artifact is an experiment plan. With no actual device ledger, it explicitly reports zero hardware measurements and makes no performance claim.
