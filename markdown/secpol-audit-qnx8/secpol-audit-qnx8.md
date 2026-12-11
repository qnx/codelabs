id: secpol-audit-qnx8
title: From QNX Security Policy to Runtime Proof
summary: Trace a multi-hop QNX 8.0 privilege path, test real resource-manager access, correlate probes with kernel events, and compile and boot the remediation engine's exact policy output.
categories: Security, Developer Tools
tags: advanced
difficulty: advanced
platforms: QNX SDP 8.0, QEMU x86_64
published: 2026-12-11
featured: false
status: published
authors: Anshika Lamba
feedback_link: https://github.com/anshika-lamba/secpol-audit/issues

# From QNX Security Policy to Runtime Proof

## Overview
Duration: 2:00

This codelab takes a QNX Neutrino 8.0 security policy from static prediction to target-side evidence. You will inspect a multi-hop type-transition path, exercise a real resource manager, distinguish policy denial from missing ability and path collision, correlate probe records with kernel events, and validate the exact policy emitted by the remediation engine.

The exercises are deliberately separated:
- The resource-manager exercise tests pathname attachment and a separate client's open.
- The kprobe/sentry exercise tests selected policy operations and kernel-event correlation.
- The challenge is a separate policy fixture.

A host-only route can replay committed evidence and run static analysis, but it does not boot QNX. A host C stub is not target evidence.

### What you'll need

- Python 3.10 or newer.
- A checkout of [secpol-audit](https://github.com/anshika-lamba/secpol-audit).
- For live target steps: QNX SDP 8.0, a valid QNX license, `qcc`, `secpolcompile`, `mkifs`, and `qemu-system-x86_64`.
- A shell and basic familiarity with C and security-policy rules.

## Step 0 — Choose the execution route
Duration: 4:00

Start with the host route if you do not have the QNX SDK. From the repository root:

```bash
python3 --version
python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install -e ".[dev]"
python3 harness/verify_offline.py
```

This verifies committed evidence and host-side behavior. It is a replay, not a fresh QNX boot.

For a live QNX run, source the SDK environment and confirm every required tool is available:

```bash
source ~/qnx800/qnxsdp-env.sh
command -v qcc secpolcompile mkifs qemu-system-x86_64
```

Do not label the host-only route as target validation. If any live prerequisite is missing, complete the host route and leave the live steps marked not run.

## Step 1 — Launch the actual resource manager
Duration: 6:00

The resource-manager experiment is separate from the kprobe/sentry telemetry harness. With QNX SDP 8.0 and QEMU configured, run:

```bash
make qemu-codelab-resmgr
```

The image pushes the resource-manager policy and verifies three distinct events:

1. `codelab_resmgr_allow_t` starts `minimal_resmgr` and attaches `/dev/codelab_allow`.
2. A separate `codelab_probe_t` process opens that path successfully.
3. `codelab_resmgr_deny_t` attempts to attach `/dev/codelab_deny` without an `allow_attach` grant and is denied with `EACCES`.

The verifier accepts only the allow → separate client open → deny sequence. Inspect the generated log and the compiled policy/image hashes. A host build of the non-QNX stub is only a compile smoke test; it does not satisfy this step.

## Step 2 — Inspect the vulnerable policy
Duration: 4:00

Run the analyzer against the two-hop policy used by the generated-remediation target:

```bash
secpol-audit check qnx_demo/mutants/M3_2hop_escalate.secpol
```

Inspect the source and identify the two type transitions:

- `ivi_ui_t → diag_helper_t`
- `diag_helper_t → can_hal_t`

The static graph predicts policy reachability. It does not, by itself, prove that either transition was exercised by a process on QNX.

## Step 3 — Run the independent probe harness
Duration: 6:00

With QNX SDP 8.0 and QEMU available, build and boot the Blast probe images:

```bash
make qemu-blast
```

The `kprobe` harness exercises selected operations in independent probe processes. The vulnerable and clean-baseline cases are separate captures; do not infer a single process traversing both edges from two independent probe PIDs.

For the host route, inspect the committed evidence with:

```bash
python3 harness/verify_offline.py
```

The replay verifies stored records; it does not create new target observations.

## Step 4 — Correlate kernel events
Duration: 6:00

Inspect the committed sentry lineage capture:

- [M3 sentry escalation log](https://github.com/anshika-lamba/secpol-audit/blob/main/evidence/qemu_logs/M3_sentry_escalate.log)
- [M0 clean sentry log](https://github.com/anshika-lamba/secpol-audit/blob/main/evidence/qemu_logs/M0_sentry_clean.log)

The M3 sentry capture records the PID lineage `16388 → 20485 → 20486` across two successful transitions. The M0 capture records the first transition denied with `EPERM` and no child process.

Keep these outcomes distinct:

- `EACCES` means the policy denied the requested pathname attachment.
- `EPERM` means the requested operation was not permitted, such as a denied type transition.
- `EEXIST` means the pathname was already occupied; it is a collision/inconclusive result, not proof of a policy denial.

A kernel event is correlated only when the documented identity constraints match. Missing, dropped, or unobservable events remain incomplete/unknown; absence of an event is not proof of denial.

## Step 5 — Analyze blast radius
Duration: 5:00

Analyze the vulnerable Blast policy and its fresh run log:

```bash
secpol-audit blast qnx_demo/mutants/M3_blast_escalate.secpol \
  --ifs qnx_demo/build_blast.ifs.in \
  --log qnx_demo/build/blast/M3_blast_escalate.log \
  --expected-probes-file qnx_demo/blast_expected_probes.json
```

The vulnerable policy is expected to produce escalation findings (exit code 1). Inspect the completeness report as well as the graph: a complete probe schedule means the declared observations were collected, not that the policy is secure.

Open the [Policy Assurance Workbench](https://anshika-lamba.github.io/secpol-audit/workbench.html) and the [Blast-Radius Explorer](https://anshika-lamba.github.io/secpol-audit/blast-explorer.html) to inspect paths, receipts, and remediation output.

## Step 6 — Generate, compile, and boot the exact remediation output
Duration: 8:00

First generate a host-side preview:

```bash
secpol-audit fix qnx_demo/mutants/M3_2hop_escalate.secpol \
  --out /tmp/M3_engine_fixed.preview.secpol --patch
secpol-audit check /tmp/M3_engine_fixed.preview.secpol
```

This is static host validation only. For the live target exercise:

```bash
source ~/qnx800/qnxsdp-env.sh
make qemu-m3-engine-fixed
```

The target recipe:

1. Runs `secpol-audit fix` against the vulnerable source policy.
2. Compiles those exact generated bytes with `secpolcompile`.
3. Embeds the compiled policy in a new IFS image.
4. Boots the image under QEMU x86_64 TCG.
5. Runs a fail-closed verifier against the generated policy and fresh serial log.

The verifier requires byte identity with a fresh remediation output, zero residual static escalation paths, direct access denied, hop 1 permitted, and hop 2 denied with `EPERM` while linked to the hop-1 child PID. Do not substitute a hand-authored fixed policy and call it the remediation engine's output.

See the [generated-policy evidence contract](https://github.com/anshika-lamba/secpol-audit/blob/main/docs/ENGINE_FIX_EVIDENCE.md) for the exact scope and limitations.

## Step 7 — Complete the challenge
Duration: 8:00

Start from a copy of the challenge policy, not the reference solution:

```bash
cp codelab/starter/challenge.secpol /tmp/my-challenge.secpol
```

Inspect the indirect escalation and repair the copy. Grade it:

```bash
python3 codelab/grade_challenge.py /tmp/my-challenge.secpol
python3 codelab/grade_challenge.py codelab/starter/challenge_solution.secpol
```

The reference solution should pass. Your candidate must remove the unsafe challenge transitions while preserving all three challenge types, the required sensor attachment and abilities, and the `web_ui_t → logger_helper_t` channel-connect behavior.

The grader is a focused exercise rubric. It is not a general policy-equivalence proof, QNX compiler-acceptance test, or live-runtime proof.

## Wrap-up — State exactly what you proved
Duration: 2:00

Record which route you completed and classify each result:

- Host/static analysis.
- Historical evidence replay.
- Fresh QNX 8.0 QEMU build and boot.
- Syscall probe only.
- Probe plus correlated kernel event.

Do not claim a fresh boot if you used replay. Do not claim runtime enforcement from parser acceptance or static graph analysis. For unresolved steps, write **not run** rather than inferring a pass.

## Troubleshooting

- **Missing QNX tools:** complete the host route; do not label it live validation.
- **`EACCES` vs `EPERM` vs `EEXIST`:** preserve the distinct policy-denial, permission-denial, and path-collision meanings.
- **`dropped > 0`:** the capture is incomplete for the affected event stream; do not infer denial.
- **`secpolgenerate` and trace saturation:** `dropped=0` is meaningful only in the independent verification boot where `secpolgenerate` is not active.
- **Single-consumer trace log:** only one `secpol_sentry` instance can consume the trace log at a time.
