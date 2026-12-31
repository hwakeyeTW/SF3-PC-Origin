# Managed package updater (schema 1 / transaction 2)

The first distribution that contains `package.manifest` must be installed in a fresh
directory by owners of v1.0.0/v1.0.1. See the Traditional Chinese and Japanese
[player installation guides](../player/). No bridge or legacy journal adoption
is supported. The published version/tag is a separate release decision.

## Package and trust

`tools/package.py --librashader-dll <pinned DLL> --zip` creates a clean
package directory, requires the pinned shader runtime, verifies the curated files,
and independently compares the archive payload to the source and manifest.
Never package private pictures or game data. The DLL license/source notice, shader
notice, AMD MIT notice and MMPX license are kept explicitly. The C API header MIT notice, conservative actual-build dependency/notice index and Rust library-specific copyright material are explicitly managed shader_runtime/ payloads; they are verified by the same existing manifest schema. A formal distribution requires dependency and license review.

The manifest is a canonical UTF-8 LF file (not a signature):

```
SF3_MANAGED_MANIFEST_1
product=SF3-PC-Origin
channel=hwakeye-mod-v
version=1.0.2
files=<count>
<lowercase sha256> TAB <decimal bytes> TAB <relative path>
```

The sample version is illustrative. No self row; hash the exact manifest bytes
as an explicit transaction file. Rows have strictly sorted UTF-8 paths, canonical
decimal and one final LF. Native and Python parsers independently check the same
bootstrap subset, identity, bounds, paths, case/prefix collisions and total bytes.
The stable namespace is intentionally broader than the present file list but
does not admit player data. A file/directory type change, case-only rename, new
root namespace or missing/modified old owned file is a manual migration condition.
Unknown names are never adopted or deleted, including identical-content collisions.

The unchanged GitHub HTTPS release source, version, tag, asset URL, size and
SHA-256 authenticate the downloaded ZIP under the existing transport/repository
trust model. The manifest is not independent authentication; the locally writable
installed ownership baseline does not defend against a hostile same-account
process or compromised official repository. Updater locks coordinate product
processes, not arbitrary external programs.

## Transaction

Native validates the current manifest and all its payload (including the current
EXE and Python bootstrap) before downloading and rechecks before starting the
existing extractor. The extractor is run with isolated flags, absolute paths,
neutral transaction cwd and a bounded Job Object. The two local Python modules
are compiled from verified source directly, without adding the converter
directory to import lookup or accepting cached bytecode. The new ZIP/stage is
validated independently; native compares exact staged files and hashes.

The union of old/new manifests yields N (add), R (replace), S (same), D (retire).
N requires destination absent. D only moves the exact old owned file to backup.
R uses ReplaceFileW with backup; S is verified without a move. The exact manifest
and EXE are the last two R steps, EXE last. No recursive live deletion or mass
directory replacement. Existing empty live directories remain. Each accessed
component is checked for reparse/alias, ordinary single-link file identity and
size/hash as appropriate. Unexpected changes stop or retain recovery evidence.

The immutable V2 journal contains length-bounded old/new manifest bytes and the
exact derived ordered steps, including sizes, hashes and absence. A flushed
temporary file is renamed to the journal before live changes. A durable commit
marker binds the journal SHA-256 only after the authentic new process reports
ready and all new files/removed paths verify. The existing proceed/parent-exit
gate remains. Before commit, interrupted recovery restores the old exact state
in reverse order; after a valid marker, verify the new state and continue
cleanup only. No version-only implicit commit. A mapped process whose version
does not match the restored/committed installation exits before normal activity.
ReplaceFileW partial state (live name absent, verified original backup, replacement
still staged) is explicitly handled; missing/invalid backup is a HOLD, never a
guess. During ordinary recovery with the new EXE still mapped, only
the final EXE replacement may use the verified fallback: if the original
MoveFileExW restore fails with exact new live file, exact old backup and absent
known stage slot, ReplaceFileW may restore the old live EXE and displace the
exact mapped new EXE to that stage slot. Only the verified restored tuple
or the recognized missing-live partial tuple is accepted. After every old
file verifies, the stale new process exits with cleanup pending and the
uncommitted journal retained; the restored old process completes verified
cleanup on the next startup. Other failures preserve recovery evidence. Payload and known scratch dirs are removed before journal, then marker
and owner residue. Unknown paths remain quarantined. Process/crash cutpoint tests
are not proof of power-loss durability or mapped Windows EXE handoff; actual
two-version handoff and release verification are separate gates.

## Verification (fixture free)

- Native parser: compile `tests/update_manifest.cpp` with MSVC C++20, then run
  its fixture-free executable; pass it to `python -B -X utf8 tests/package_manifest_python.py --native <exe>`.
- Transaction: use the developer prompt command in `tests/update.py`; its
  synthetic adapter exercises real update core with synthetic bytes and simulated
  child-ready callback, not an actual game/new launcher. Source policy, ownership,
  stage, D/N/R/S, manifest/EXE swap, crash/rollback/cleanup, modified bootstrap
  zero subprocess, and protected file checks are independent oracles.
- Actual packed archive: compare all regular members (including manifest) to
  the clean directory, run both admitted native manifest parser and bundled
  Python extractor in a fresh scratch folder, and verify legacy extractor rejects
  without writing a stage. Do not run the candidate game or use player data.
