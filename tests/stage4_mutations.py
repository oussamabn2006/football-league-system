#!/usr/bin/env python3
"""
Mutation check for Stage 4 (run it yourself; nothing here has been run by the author).

Each entry breaks one line of src/stage4.c on a COPY of the project, builds test_stage4 with gcc
and runs it. A mutation is KILLED if the build fails or the test program exits non-zero,
and SURVIVED if every test still passes. Survivors need a look: either the test is missing
or the mutant is equivalent (the entry notes where that is possible).

    python tests/stage4_mutations.py            # all mutations
    python tests/stage4_mutations.py M05 M12    # some of them

Run it from the project root (the folder that contains src/, include/, tests/).
Needs gcc on the PATH. Takes about (number of mutations) x (build + test time), roughly 25 s each.
"""
import os, shutil, subprocess, sys, tempfile, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
TEST = "tests/tests/test_stage4.c"
SRC = ["src/stage4.c", "src/logreg.c", "src/ml_metrics.c", "src/ml2_dataset.c", "src/ml2_metrics.c", "src/ml2_pipeline.c",
       "src/feature_builder.c", "src/feature_builder_v2.c", "src/market_features.c", "src/historical_data.c", "src/csv_reader.c"]

F = "src/stage4.c"
TEST_ASSERTIONS = {
    "M15": ('run_test("fold bookkeeping and guards", test_fold_bookkeeping_and_guards);',
            'strstr(error, "after the last allowed season") != NULL'),
    "M33": ('run_test("match log loss and the date-block bootstrap against an oracle", test_match_log_loss_and_bootstrap);',
            "s4_match_log_loss(z, 0) - (-log(1e-15))"),
}
M = [
 ("M01 C2 uses GAP instead of SQ", F, "add_range(&g_candidate[2], S4_SQ_FIRST, S4_SQ_FIRST + S4_SQ_COUNT - 1);", "add_range(&g_candidate[2], 28, 33);"),
 ("M02 C1 uses LOW instead of GAP", F, "add_range(&g_candidate[1], 28, 33);", "add_range(&g_candidate[1], 34, 39);"),
 ("M03 C0 loses the H2H and LG inputs", F, "add_range(&g_candidate[0], 0, 42);", "add_range(&g_candidate[0], 0, 39);"),
 ("M04 C4a starts in 1992", F, "g_candidate[4].first_season = 2000;", "g_candidate[4].first_season = 1992;"),
 ("M05 C4b starts in 2000", F, "g_candidate[5].first_season = 2004;", "g_candidate[5].first_season = 2000;"),
 ("M06 C4b loses inputs", F, "add_range(&g_candidate[5], 0, 42);", "add_range(&g_candidate[5], 0, 33);"),
 ("M07 inner train ends one season too late", F, "fold->inner_last = eval_season - 3;", "fold->inner_last = eval_season - 2;"),
 ("M08 inner validation starts one season too early", F, "fold->val_first = eval_season - 2;", "fold->val_first = eval_season - 3;"),
 ("M09 outer training includes the evaluated season", F, "fold->outer_last = eval_season - 1;", "fold->outer_last = eval_season;"),
 ("M10 empty-inner-train guard off by one", F, "return first_season <= eval_season - 3 ? 0 : -1;", "return first_season < eval_season - 3 ? 0 : -1;"),
 ("M11 squares use the neighbouring GAP column", F, "* wide[S4_GAP_FIRST + k];", "* wide[S4_GAP_FIRST + k + 1];"),
 ("M12 test rows in memory are tolerated", F, "if (parts[SPLIT_TEST].count != 0)", "if (parts[SPLIT_TEST].count > 100000)"),
 ("M13 season 2021 tolerated when loading rows", F, "if (d->season[i] > S4_LAST_ALLOWED_SEASON)", "if (d->season[i] > S4_LAST_ALLOWED_SEASON + 1)"),
 ("M14 season guard of s4_run removed", F, "if (rows->season[i] > S4_LAST_ALLOWED_SEASON)", "if (rows->season[i] > 2030)"),
 ("M15 season guard of s4_run_fold removed", F, "if (eval_season > S4_LAST_ALLOWED_SEASON)", "if (eval_season > 2030)"),
 ("M16 selection stops one season early (EQUIVALENT-RISK if the same lambda wins)", F, "options.selection_last_season = eval_season - 1;", "options.selection_last_season = eval_season - 2;"),
 ("M17 pack_rows takes one season too many", F, "if (rows->season[i] < lo || rows->season[i] > hi)", "if (rows->season[i] < lo || rows->season[i] > hi + 1)"),
 ("M18 evaluation slot holds two seasons", F, "pack_rows(&parts[SPLIT_TEST], rows, candidate, eval_season, eval_season) != 0)", "pack_rows(&parts[SPLIT_TEST], rows, candidate, eval_season, eval_season + 1) != 0)"),
 ("M19 upper bound taken at the 95th percentile", F, "out->upper99 = means[rank_index(resamples, 990)];", "out->upper99 = means[rank_index(resamples, 950)];"),
 ("M20 lower bound taken at the 5th percentile", F, "out->lo95 = means[rank_index(resamples, 25)];", "out->lo95 = means[rank_index(resamples, 50)];"),
 ("M21 nearest rank becomes floor", F, "size_t rank = (resamples * permille + 999u) / 1000u;", "size_t rank = (resamples * permille) / 1000u;"),
 ("M22 bootstrap seed derivation changed", F, "rng = splitmix64(&seed_state);", "rng = splitmix64(&seed_state) ^ 1ULL;"),
 ("M23 block draw uses another bit range", F, "size_t pick = (size_t)(xorshift64star(&rng) % (unsigned long long)blocks);", "size_t pick = (size_t)((xorshift64star(&rng) >> 1) % (unsigned long long)blocks);"),
 ("M24 R1 accepts an upper bound of 0", F, "if (!(upper99 < 0.0))", "if (!(upper99 <= 0.0))"),
 ("M25 R2 threshold strict", F, "if (!(delta <= -S4_MIN_EFFECT))", "if (!(delta < -S4_MIN_EFFECT))"),
 ("M26 R3 accepts 3 folds", F, "if (folds_better < S4_MIN_FOLDS_BETTER)", "if (folds_better < S4_MIN_FOLDS_BETTER - 1)"),
 ("M27 R4 strict", F, "if (!walk_known || !(walk_delta <= 0.0))", "if (!walk_known || !(walk_delta < 0.0))"),
 ("M28 pair orientation swapped", F, "const S4CandidateResult *a = &study->cand[d->a], *b = &study->cand[d->b];", "const S4CandidateResult *a = &study->cand[d->b], *b = &study->cand[d->a];"),
 ("M29 folds-better counted twice", F, "r->folds_better++;", "r->folds_better += 2;"),
 ("M30 adoption picks the worst passer (EQUIVALENT-RISK if only one candidate passes)", F, "study->pooled_log_loss[PAIRS[p].a] < study->pooled_log_loss[study->adopted]", "study->pooled_log_loss[PAIRS[p].a] > study->pooled_log_loss[study->adopted]"),
 ("M31 walk-forward runs in a primary-only study", F, "compare_pair(study, p, !study->options.primary_only, error, error_size)", "compare_pair(study, p, true, error, error_size)"),
 ("M32 fold-to-season map shifted", F, "S4_PRIMARY_FIRST + fold_index : S4_WALK_FIRST + (fold_index - S4_FOLDS_PRIMARY)", "S4_PRIMARY_FIRST + fold_index + 1 : S4_WALK_FIRST + (fold_index - S4_FOLDS_PRIMARY)"),
 ("M33 log-loss clamp changed", F, "if (v < 1e-15)", "if (v < 1e-12)"),
 ("M34 packing reads the wrong master column for SQ", F, "wide[j] = rows->x[i * S4_WIDE + (size_t)c->input[j]];", "wide[j] = rows->x[i * S4_WIDE + (size_t)(c->input[j] % ML2_WIDE)];"),
 ("M35 report drops the not-fresh disclosure", F, "are NOT fresh. %s", "are old. %s"),
 ("M36 report drops the test-rows statement", F, "Test rows in memory: 0.", "Test rows in memory: none."),
 ("M37 chosen lambda not recorded", F, "out->lambda = e.model.lambda;", "out->lambda = 0.0;"),
 ("M38 inner validation log loss not recorded (EQUIVALENT: with selection_last_season = S-1 the selection rows are all validation rows, so both values are identical)", F, "out->inner_val_log_loss = e.grid[e.chosen].selection_log_loss;", "out->inner_val_log_loss = e.validation.log_loss;"),
 ("M39 anchor trains on one season less", F, "c0->first_season, 2015)", "c0->first_season, 2014)"),
 ("M40 fold run without the refit (final = false)", F, "ml2_run_experiment(parts, &set, true, &options, &e, message, sizeof message)", "ml2_run_experiment(parts, &set, false /* M40 */, &options, &e, message, sizeof message)"),
]

def main():
    only = sys.argv[1:]
    results = []
    print("Source root: %s" % ROOT, flush=True)
    for name, rel, old, new in M:
        if only and name.split()[0] not in only:
            continue
        work = tempfile.mkdtemp(prefix="s4mut_")
        try:
            for d in ("include", "src", "tests"):
                shutil.copytree(os.path.join(ROOT, d), os.path.join(work, d))
            mutation_id = name.split()[0]
            if mutation_id in TEST_ASSERTIONS:
                test_path = os.path.join(work, TEST)
                with open(test_path, newline="") as f:
                    test_text = f.read()
                missing = [marker for marker in TEST_ASSERTIONS[mutation_id] if marker not in test_text]
                if missing:
                    results.append((name, "BAD-TEST-COPY (missing %d assertion/registration marker(s))" % len(missing)))
                    print(name, results[-1][1], flush=True)
                    continue
            path = os.path.join(work, rel)
            with open(path, newline="") as f:
                text = f.read()
            if text.count(old) != 1:
                results.append((name, "BAD-PATTERN (%d matches)" % text.count(old))); print(results[-1][0], results[-1][1], flush=True); continue
            mutated_text = text.replace(old, new)
            if mutated_text.count(new) != 1 or old in mutated_text:
                results.append((name, "BAD-MUTATION (replacement verification failed)"))
                print(name, results[-1][1], flush=True)
                continue
            with open(path, "w", newline="") as f:
                f.write(mutated_text)
            with open(path, newline="") as f:
                written_text = f.read()
            if written_text != mutated_text:
                results.append((name, "BAD-MUTATION (temporary source did not match the replacement)"))
                print(name, results[-1][1], flush=True)
                continue
            exe = os.path.join(work, "t.exe" if os.name == "nt" else "t")
            t0 = time.time()
            b = subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Iinclude", "-Itests", "tests/tests/test_stage4.c"] + SRC + ["-lm", "-o", exe],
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
            documented = "(EQUIVALENT:" in name
            print("NOT KILLED%s:" % (" (documented equivalent mutant)" if documented else ""), name, s)
            open_survivors += 0 if documented else 1
    return 0 if open_survivors == 0 else 1

if __name__ == "__main__":
    sys.exit(main())
