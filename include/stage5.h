#ifndef STAGE5_H
#define STAGE5_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "ml2_model.h"
#include "ml2_pipeline.h"
#include "stage4.h"

/*
 * Stage 5: freeze of the Stage 4 winner (C0) and preparation of the final test evaluation.
 *
 * THIS MODULE NEVER EVALUATES THE TEST SPLIT. It never loads test rows, never parses a test
 * result letter or a test feature value, and the final evaluation is disabled at compile time
 * (S5_FINAL_ENABLED = 0). What it does:
 *   - verifies that the frozen configuration is exactly Stage 4's C0 (43 odds-free inputs, 0..42, from 1992);
 *   - verifies data/stage4_decision.txt (candidate C0, test_split_evaluated=no);
 *   - counts, per test season, how many test rows the final evaluation will be able to score,
 *     reading ONLY the columns season, h_n5 and a_n5 (never a result letter or a feature value);
 *   - fits the frozen model from seasons up to 2020 only (lambda on 2019-2020, refit on all <= 2020),
 *     saves it, and fingerprints it, so the final evaluation can only SCORE this file;
 *   - provides the approval/lock gate the future final evaluation must pass (always closed here).
 *
 * Frozen protocol (proposal A, requires the project owner's approval before the final run):
 *   inner train 1992..2018, lambda chosen by the log loss on 2019-2020 (grid 0,1e-4,1e-3,1e-2,1e-1,1, ties: the
 *   smaller lambda), preprocessing and model refitted ONCE on 1992..2020, then 2021..2025 scored by that
 *   single model. This is the Stage 4 fold of the evaluated season 2021, with every later season scored by
 *   the same model (no refitting on test labels).
 */

#define S5_FINAL_ENABLED 0                  /* compile-time switch; the final evaluation is NOT implemented in this stage */
#define S5_TEST_FIRST_SEASON 2021
#define S5_TEST_LAST_SEASON 2025            /* scored seasons 2021..2025 (season start years) */
#define S5_SCAN_SEASONS 10                  /* the scan lists 2021..2030 so that unexpected later seasons are visible */
#define S5_FROZEN_INPUTS 43
#define S5_FROZEN_FIRST_SEASON 1992
#define S5_ANCHOR_LOG_LOSS 0.973310         /* Stage 3 / Stage 4 anchor: C0 validation log loss, train <= 2015 */
#define S5_ANCHOR_TOLERANCE 5e-6
#define S5_APPROVAL_TOKEN "I APPROVE THE STAGE 5 FINAL EVALUATION"

/* ---- frozen configuration ---- */

/* Name of frozen input i (0..42), or "" . Written out literally, independent of ml2_input_name. */
const char *s5_frozen_name(int i);

/* 0 if candidate C0 of Stage 4, the ML2 odds-free set and the literal list above all agree; else -1 with a message. */
int s5_verify_frozen(char *error, size_t error_size);

/* 0 if the Stage 4 decision file names C0 with exactly the frozen inputs and says the test split was not evaluated. */
int s5_verify_decision_file(const char *path, char *error, size_t error_size);

/* ---- test-split eligibility (no labels, no feature values) ---- */

typedef struct
{
    size_t rows_scanned;                            /* all data rows of the file */
    size_t nontest_rows;                            /* train / validation rows: only their season was read */
    size_t test_rows;                               /* rows of seasons >= 2021 */
    size_t total[S5_SCAN_SEASONS];                  /* per season 2021..2030 */
    size_t eligible[S5_SCAN_SEASONS];               /* both teams with >= FEATURE_MIN_HISTORY previous matches */
    size_t beyond_scan;                             /* seasons after 2030 */
} S5TestScan;

/* Reads only the columns season, h_n5, a_n5. 0 or -1 with a message naming the line. */
int s5_scan_test_eligibility(const char *features_path, S5TestScan *scan, char *error, size_t error_size);

/* Rows of the scored seasons 2021..2025 */
size_t s5_scan_scored_total(const S5TestScan *scan);
size_t s5_scan_scored_eligible(const S5TestScan *scan);
size_t s5_scan_out_of_scope(const S5TestScan *scan);   /* rows of seasons 2026.. (never scored) */

/* ---- the frozen fit (seasons <= 2020 only) ---- */

typedef struct
{
    Ml2Model model;                                 /* trained on 1992..2020, label "stage5-C0-frozen" */
    double lambda;
    size_t grid_count;
    double grid_lambda[ML2_MAX_GRID];
    double grid_selection_log_loss[ML2_MAX_GRID];   /* inner train 1992..2018, scored on 2019-2020 */
    double inner_val_log_loss;                      /* of the chosen lambda */
    size_t inner_train_rows, inner_val_rows, final_rows;
    int inner_last_season, val_first_season, val_last_season;
} S5Freeze;

/*
 * `rows` must come from s4_rows_from_ml2 (train and validation only). pipeline NULL = the ML2 default grid.
 * Refuses rows after 2020. 0 or -1.
 */
int s5_freeze_fit(const S4Rows *rows, const Ml2PipelineOptions *pipeline, S5Freeze *out, char *error, size_t error_size);

/* ---- outputs ---- */

/* 64-bit FNV-1a of a file's bytes (a fingerprint, not a security hash). 0 or -1. */
int s5_fingerprint_file(const char *path, unsigned long long *hash);

void s5_print_protocol(FILE *out);
void s5_write_manifest(FILE *out, const S5Freeze *freeze, const S5TestScan *scan, unsigned long long model_fingerprint, double anchor);
void s5_write_report(FILE *out, const S5Freeze *freeze, const S5TestScan *scan, unsigned long long model_fingerprint, double anchor);

/* <prefix>_frozen_model.txt, _manifest.txt, _preparation_report.md. Refuses to overwrite an existing manifest. */
int s5_write_outputs(const char *prefix, const S5Freeze *freeze, const S5TestScan *scan, double anchor, bool overwrite, char *error, size_t error_size);

/* ---- the gate of the future final evaluation (closed) ---- */

/* Creates the lock file; -1 if it already exists. */
int s5_lock_create(const char *lock_path, char *error, size_t error_size);

/*
 * 0 only if `enabled`, the approval file contains the line S5_APPROVAL_TOKEN, and the lock file does not exist.
 * Otherwise -1 with the reason. `enabled` is a parameter so that the logic can be tested.
 */
int s5_final_gate_check(bool enabled, const char *approval_path, const char *lock_path, char *error, size_t error_size);

/* The real gate: s5_final_gate_check(S5_FINAL_ENABLED != 0, ...). Always -1 in this stage. */
int s5_final_gate(const char *approval_path, const char *lock_path, char *error, size_t error_size);

#endif
