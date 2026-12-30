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

## Blood

The pinned Blood proof in blood/ model-checks the promotion state machine and contains an intentionally unsafe mutant. It proves that static and compiler checks alone cannot authorize promotion. Blood remains test-only; the Mesa/Turnip driver stays in C/C++. NIR store-forward stays fixed during this experiment series because it does not yet have a separately validated on/off build control.

Blood is pinned to v0.0.28 because the language is pre-alpha and not suitable as a production dependency.

## Run

    python3 -m unittest discover -s performance/a840-forge/learning -p 'test_*.py' -v
    python3 performance/a840-forge/learning/learner.py plan --output /tmp/a840-plan.json

The CI artifact is an experiment plan. With no actual device ledger, it explicitly reports zero hardware measurements and makes no performance claim.
