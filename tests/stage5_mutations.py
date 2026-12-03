#!/usr/bin/env python3
"""
Mutation check for Stage 5 (run it yourself; nothing here has been run by the author).

Each entry breaks one line of src/stage5.c (or include/stage5.h) on a COPY of the project, builds
test_stage5 with gcc and runs it. KILLED = the build fails or the tests exit non-zero.
SURVIVED = every test still passes; look at those. Entries marked EQUIVALENT-RISK may survive
without being a real gap (explained in the entry).

    python tests/stage5_mutations.py            # all
    python tests/stage5_mutations.py M03 M12    # some

Run it from the project root. Needs gcc on the PATH.
"""
import os, shutil, subprocess, sys, tempfile, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SRC = ["src/stage5.c", "src/stage4.c", "src/logreg.c", "src/ml_metrics.c", "src/ml2_dataset.c", "src/ml2_model.c", "src/ml2_metrics.c",
       "src/ml2_pipeline.c", "src/feature_builder.c", "src/feature_builder_v2.c", "src/market_features.c", "src/historical_data.c", "src/csv_reader.c"]

F = "src/stage5.c"
H = "include/stage5.h"
M = [
 ("M01 frozen input names h_gf10/a_gf10 swapped", F, '"h_gf10", "a_gf10"', '"a_gf10", "h_gf10"'),
 ("M02 decision file: candidate line expects C1", F, 'strcmp(line, "candidate=C0") == 0', 'strcmp(line, "candidate=C1") == 0'),
 ("M03 decision file: primary_only=yes accepted instead of no", F, 'strcmp(line, "primary_only=no") == 0', 'strcmp(line, "primary_only=yes") == 0'),
 ("M04 decision file: test_split_evaluated=yes accepted", F, 'strcmp(line, "test_split_evaluated=no") == 0', 'strcmp(line, "test_split_evaluated=yes") == 0'),
 ("M05 decision file: inputs=42 expected", F, 'strcmp(line, "inputs=43") == 0', 'strcmp(line, "inputs=42") == 0'),
 ("M06 decision file: first season 2000 expected", F, 'strcmp(line, "first_training_season=1992") == 0', 'strcmp(line, "first_training_season=2000") == 0'),
 ("M07 decision file: input line parse count", F, '"%d:%79s", &index, name) != 2', '"%d:%79s", &index, name) != 3'),
 ("M08 scan: test and non-test rows inverted", F, 'if (feature_split_of(season) != SPLIT_TEST)', 'if (feature_split_of(season) == SPLIT_TEST)'),
 ("M09 scan: eligibility needs only one team", F, 'if (h_n5 >= FEATURE_MIN_HISTORY && a_n5 >= FEATURE_MIN_HISTORY)', 'if (h_n5 >= FEATURE_MIN_HISTORY || a_n5 >= FEATURE_MIN_HISTORY)'),
 ("M10 scan: history threshold off by one", F, 'if (h_n5 >= FEATURE_MIN_HISTORY && a_n5 >= FEATURE_MIN_HISTORY)', 'if (h_n5 > FEATURE_MIN_HISTORY && a_n5 > FEATURE_MIN_HISTORY)'),
 ("M11 scored total includes 2026", F, 'return sum_range(scan->total, 0, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON);', 'return sum_range(scan->total, 0, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON + 1);'),
 ("M12 scored eligible stops one season early", F, 'return sum_range(scan->eligible, 0, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON);', 'return sum_range(scan->eligible, 0, S5_TEST_LAST_SEASON - S5_TEST_FIRST_SEASON - 1);'),
 ("M13 inner train reaches into the validation seasons", F, 'pack_frozen(&parts[SPLIT_TRAIN], rows, fold.inner_first, fold.inner_last)', 'pack_frozen(&parts[SPLIT_TRAIN], rows, fold.inner_first, fold.inner_last + 1)'),
 ("M14 frozen fit accepts rows after 2020", F, 'if (rows->season[i] > S4_LAST_ALLOWED_SEASON)', 'if (rows->season[i] > 2030)'),
 ("M15 frozen input 42 dropped from the packing", F, 'wide[j] = j < S5_FROZEN_INPUTS ? rows->x[i * S4_WIDE + (size_t)j] : NAN;', 'wide[j] = j < S5_FROZEN_INPUTS - 1 ? rows->x[i * S4_WIDE + (size_t)j] : NAN;'),
 ("M16 lambda selected on 2019 only", F, 'options.selection_last_season = fold.val_last;', 'options.selection_last_season = fold.val_first;'),
 ("M17 an existing frozen model is silently replaced", F, 'if (!overwrite && (file_exists(manifest_path) || file_exists(model_path)))', 'if (false && (file_exists(manifest_path) || file_exists(model_path)))'),
 ("M18 fingerprint xor becomes add", F, 'h ^= (unsigned char)c;', 'h += (unsigned char)c;'),
 ("M19 fingerprint prime changed", F, '1099511628211ULL', '1099511628213ULL'),
 ("M20 the final gate opens without the compile-time switch", F, 'if (!enabled)', 'if (false)'),
 ("M21 the approval line may be any prefix", F, 'if (strcmp(line, S5_APPROVAL_TOKEN) == 0)', 'if (strncmp(line, S5_APPROVAL_TOKEN, 10) == 0)'),
 ("M22 approval not required", F, 'if (!approved)', 'if (false)'),
 ("M23 the lock refusal message is lost", F, 'set_error(error, error_size, "The lock file %s exists: the final evaluation was already started and must not be repeated.", lock_path);', '(void)0;'),
 ("M24 final evaluation enabled at compile time", H, '#define S5_FINAL_ENABLED 0 ', '#define S5_FINAL_ENABLED 1 '),
 ("M25 manifest claims the final evaluation is enabled", F, 'fprintf(out, "final_evaluation_enabled=%s\\n", S5_FINAL_ENABLED ? "yes" : "no");', 'fprintf(out, "final_evaluation_enabled=yes\\n");'),
 ("M26 manifest lambda printed with low precision", F, 'fprintf(out, "lambda=%.17g\\n", freeze->lambda);', 'fprintf(out, "lambda=%.3g\\n", freeze->lambda);'),
]

def main():
    only = sys.argv[1:]
    results = []
    for name, rel, old, new in M:
        if only and name.split()[0] not in only:
            continue
        work = tempfile.mkdtemp(prefix="s5mut_")
        try:
            for d in ("include", "src", "tests"):
                shutil.copytree(os.path.join(ROOT, d), os.path.join(work, d))
            path = os.path.join(work, rel)
            with open(path, newline="") as f:
                text = f.read()
            if text.count(old) != 1:
                results.append((name, "BAD-PATTERN (%d matches)" % text.count(old))); print(name, results[-1][1], flush=True); continue
            with open(path, "w", newline="") as f:
                f.write(text.replace(old, new))
            exe = os.path.join(work, "t.exe" if os.name == "nt" else "t")
            t0 = time.time()
            b = subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Iinclude", "-Itests", "tests/tests/test_stage5.c"] + SRC + ["-lm", "-o", exe],
                               cwd=work, capture_output=True, text=True)
            if b.returncode != 0:
                results.append((name, "KILLED (does not compile)")); print(name, results[-1][1], flush=True); continue
            try:
                r = subprocess.run([exe], cwd=work, capture_output=True, text=True, timeout=600)
                fails = [l.strip() for l in r.stdout.splitlines() if "FAIL line" in l]
                status = "KILLED" if r.returncode != 0 else "SURVIVED"
                detail = fails[0][:110] if fails else "rc=%d" % r.returncode
            except subprocess.TimeoutExpired:
                status, detail = "KILLED", "timeout"
            results.append((name, status + " " + detail)); print(name, status, detail, "%.0fs" % (time.time() - t0), flush=True)
        finally:
            shutil.rmtree(work, ignore_errors=True)
    killed = sum(1 for _, s in results if s.startswith("KILLED"))
    print("\n%d of %d mutations killed" % (killed, len(results)))
    open_survivors = 0
    for name, s in results:
        if not s.startswith("KILLED"):
            print("NOT KILLED:", name, s)
            open_survivors += 1
    return 0 if open_survivors == 0 else 1

if __name__ == "__main__":
    sys.exit(main())
