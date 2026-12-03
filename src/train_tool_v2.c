#include "ml2_dataset.h"
#include "ml2_metrics.h"
#include "ml2_model.h"
#include "ml2_pipeline.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void emit(FILE *report, const char *fmt, ...)
{
    va_list args, copy;
    va_start(args, fmt);
    va_copy(copy, args);
    vprintf(fmt, args);
    if (report != NULL)
        vfprintf(report, fmt, copy);
    va_end(copy);
    va_end(args);
}

static void print_metrics(FILE *report, const char *name, const MlMetrics *m)
{
    static const char *classes[] = {"Home", "Draw", "Away"};

    emit(report, "\n### %s (n=%zu)\n", name, m->n);
    emit(report, "Accuracy: %.4f (95%% margin: %.4f)\n",
         m->accuracy, m->accuracy_margin);
    emit(report, "Macro-F1: %.4f\n", m->macro_f1);

    if (m->has_probabilities)
        emit(report, "Log loss: %.6f | Brier: %.6f\n",
             m->log_loss, m->brier);

    emit(report, "\n| Class | Precision | Recall | F1 |\n");
    emit(report, "|---|---:|---:|---:|\n");

    for (int c = 0; c < 3; ++c)
        emit(report, "| %s | %.4f | %.4f | %.4f |\n",
             classes[c], m->precision[c], m->recall[c], m->f1[c]);

    emit(report, "\nConfusion matrix (rows=true, columns=predicted):\n");
    emit(report, "| | Home | Draw | Away |\n|---|---:|---:|---:|\n");

    for (int r = 0; r < 3; ++r)
        emit(report, "| %s | %zu | %zu | %zu |\n",
             classes[r], m->confusion[r][0],
             m->confusion[r][1], m->confusion[r][2]);
}

int main(int argc, char **argv)
{
    const char *features_path =
        argc > 1 ? argv[1] : "data/features_v2.csv";
    const char *model_path =
        argc > 2 ? argv[2] : "data/model_v2_odds_free.txt";
    const char *report_path =
        argc > 3 ? argv[3] : "data/model_v2_odds_free_report.md";

    if (argc > 4)
    {
        fprintf(stderr,
                "Usage: %s [features.csv] [model.txt] [report.md]\n",
                argv[0]);
        return 2;
    }

    FILE *report = fopen(report_path, "w");
    if (report == NULL)
    {
        fprintf(stderr, "Cannot create report: %s\n", report_path);
        return 1;
    }

    Ml2Data parts[SPLIT_COUNT] = {0};
    Ml2LoadReport load_report = {0};
    Ml2LoadOptions load_options = ml2_default_load_options();
    Ml2PipelineOptions pipeline_options = ml2_default_pipeline_options();
    Ml2FeatureSet set = {0};
    Ml2Experiment experiment = {0};
    Ml2Model reloaded = {0};
    char error[512] = {0};
    int exit_code = 1;

    /* Critical: do not load test rows. */
    load_options.load_test = false;

    emit(report, "# Stage 2 — Odds-free ML experiment\n\n");
    emit(report, "- Features: %s\n", features_path);
    emit(report, "- Feature set: all 43 odds-free inputs\n");
    emit(report, "- Test loading: disabled\n");
    emit(report, "- Final evaluation: disabled\n");
    emit(report, "- Selection cutoff: 2018\n");
    emit(report, "- Confirmation: later validation seasons\n\n");

    if (ml2_feature_set_from_groups(ML2_MASK_ODDS_FREE, &set) != 0 ||
        set.count != ML2_ODDS_FREE_INPUTS)
    {
        emit(report, "ERROR: could not construct the 43-input feature set.\n");
        goto cleanup;
    }

    emit(report, "Loading dataset...\n");

    if (ml2_load(features_path, NULL, &load_options, parts,
                 &load_report, error, sizeof error) != 0)
    {
        emit(report, "ERROR loading dataset: %s\n", error);
        goto cleanup;
    }

    emit(report, "Rows read: %zu\n", load_report.rows_read);
    emit(report, "Usable rows loaded: %zu\n", load_report.usable);
    emit(report, "Excluded for insufficient history: %zu\n",
         load_report.excluded);
    emit(report, "Test rows skipped unread: %zu\n",
         load_report.skipped_test_rows);
    emit(report, "Train rows filtered: %zu\n\n",
         load_report.train_filtered);

    emit(report, "Train rows: %zu\n",
         parts[SPLIT_TRAIN].count);
    emit(report, "Validation rows: %zu\n",
         parts[SPLIT_VALIDATION].count);
    emit(report, "Test rows in memory: %zu\n\n",
         parts[SPLIT_TEST].count);

    if (parts[SPLIT_TEST].count != 0)
    {
        emit(report, "ERROR: test rows unexpectedly loaded. Aborting.\n");
        goto cleanup;
    }

    emit(report, "Starting experiment (final=false)...\n");

    if (ml2_run_experiment(parts, &set, false, &pipeline_options,
                           &experiment, error, sizeof error) != 0)
    {
        emit(report, "ERROR running experiment: %s\n", error);
        goto cleanup;
    }

    if (experiment.final || experiment.test_evaluated ||
        experiment.test_rows != 0)
    {
        emit(report, "ERROR: test evaluation was unexpectedly performed.\n");
        goto cleanup;
    }

    emit(report, "\n## Experiment configuration\n");
    emit(report, "Features used: %d\n", experiment.model.set.count);
    emit(report, "Training rows used: %zu\n", experiment.train_rows);
    emit(report, "Selection rows: %zu\n", experiment.selection_rows);
    emit(report, "Confirmation rows: %zu\n", experiment.confirmation_rows);
    emit(report, "Validation rows: %zu\n", experiment.validation_rows);

    emit(report, "\n## Lambda grid\n\n");
    emit(report, "| Lambda | Selection log loss | Accuracy | Macro-F1 | Iterations | Converged |\n");
    emit(report, "|---:|---:|---:|---:|---:|---|\n");

    for (size_t i = 0; i < experiment.grid_count; ++i)
    {
        const Ml2GridEntry *g = &experiment.grid[i];
        emit(report, "| %.6g | %.6f | %.4f | %.4f | %d | %s |\n",
             g->lambda, g->selection_log_loss,
             g->selection_accuracy, g->selection_macro_f1,
             g->iterations, g->converged ? "yes" : "no");
    }

    emit(report, "\nSelected lambda: %.8g\n",
         experiment.model.lambda);

    print_metrics(report, "Training", &experiment.fit_set);
    print_metrics(report, "Selection", &experiment.selection);

    if (experiment.confirmation_rows > 0)
        print_metrics(report, "Confirmation", &experiment.confirmation);

    print_metrics(report, "Full validation", &experiment.validation);

    if (experiment.validation_rows > 0)
    {
        double auc = ml2_draw_auc(experiment.validation_proba,
                                  experiment.validation_y,
                                  experiment.validation_rows);
        Ml2CalGroup groups[ML2_CAL_GROUPS];
        double calibration = ml2_calibration(
            experiment.validation_proba, experiment.validation_y,
            experiment.validation_rows, 1, groups);

        emit(report, "\n## Draw diagnostics — full validation\n");
        emit(report, "Draw AUC: %.6f\n", auc);
        emit(report, "Draw calibration mean absolute gap: %.6f\n",
             calibration);
        emit(report, "\n| Group | Rows | Mean predicted draw | Observed draw rate |\n");
        emit(report, "|---:|---:|---:|---:|\n");

        for (int i = 0; i < ML2_CAL_GROUPS; ++i)
            emit(report, "| %d | %zu | %.4f | %.4f |\n",
                 i + 1, groups[i].n,
                 groups[i].mean_predicted, groups[i].observed);
    }

    /* Label the saved artifact clearly. */
    snprintf(experiment.model.label, sizeof experiment.model.label,
             "odds_free_43");

    if (ml2_model_save(model_path, &experiment.model,
                       error, sizeof error) != 0)
    {
        emit(report, "\nERROR saving model: %s\n", error);
        goto cleanup;
    }

    emit(report, "\nModel saved: %s\n", model_path);

    /* Reload and verify every validation probability. */
    if (ml2_model_load(model_path, &reloaded,
                       error, sizeof error) != 0)
    {
        emit(report, "ERROR reloading model: %s\n", error);
        goto cleanup;
    }

    double max_difference = 0.0;

    for (size_t i = 0; i < experiment.validation_rows; ++i)
    {
        size_t index = experiment.validation_index[i];

        if (index >= parts[SPLIT_VALIDATION].count)
        {
            emit(report, "ERROR: invalid validation row index.\n");
            goto cleanup;
        }

        double p[3];
        ml2_model_proba(
            &reloaded,
            parts[SPLIT_VALIDATION].x + index * ML2_WIDE,
            p);

        for (int c = 0; c < 3; ++c)
        {
            double difference =
                fabs(p[c] - experiment.validation_proba[i * 3 + c]);

            if (difference > max_difference)
                max_difference = difference;
        }
    }

    emit(report, "\n## Artifact verification\n");
    emit(report, "Model reload: successful\n");
    emit(report, "Validation predictions checked: %zu\n",
         experiment.validation_rows);
    emit(report, "Maximum probability difference: %.17g\n",
         max_difference);

    if (max_difference > 1e-12)
    {
        emit(report, "ERROR: saved model does not reproduce predictions.\n");
        goto cleanup;
    }

    emit(report, "\n## Test-set protection\n");
    emit(report, "Test rows loaded: 0\n");
    emit(report, "Test evaluation performed: NO\n");
    emit(report, "Final refit performed: NO\n");

    emit(report, "\nSTATUS: SUCCESS\n");
    emit(report, "Report saved: %s\n", report_path);

    exit_code = 0;

cleanup:
    if (exit_code != 0)
        emit(report, "\nExperiment failed. Do not treat this run as a result.\n");

    ml2_experiment_free(&experiment);
    ml2_data_free_all(parts);
    fclose(report);

    return exit_code;
}