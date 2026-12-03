/*
 * train_tool: trains and evaluates the match-outcome model (logistic
 * regression) on the feature file and prints a report.
 *
 *   train_tool FEATURES_CSV [--final] [--model MODEL_TXT] [--report REPORT_MD]
 *
 * Without --final the test set is NOT used: the tool tunes lambda on the
 * validation set and reports the model trained on the training set.
 * With --final it refits on train + validation with the chosen lambda and
 * evaluates on the test set exactly once. Do this once, at the very end:
 * every time the test result influences a decision, it stops being a test.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ml_dataset.h"
#include "ml_metrics.h"
#include "ml_model.h"
#include "ml_pipeline.h"

static const char *CLASS_NAME[ML_CLASSES] = { "home win", "draw", "away win" };

static void metrics_table(FILE *out, const char *title, const MlMetrics *m)
{
    fprintf(out, "**%s** (%zu matches): accuracy %.1f%% (±%.1f), macro-F1 %.3f", title, m->n, 100 * m->accuracy,
            100 * m->accuracy_margin, m->macro_f1);

    if (m->has_probabilities)
        fprintf(out, ", log loss %.4f, Brier %.4f", m->log_loss, m->brier);

    fprintf(out, "\n\n| class | precision | recall | F1 |\n|---|---|---|---|\n");

    for (int k = 0; k < ML_CLASSES; k++)
        fprintf(out, "| %s | %.3f | %.3f | %.3f |\n", CLASS_NAME[k], m->precision[k], m->recall[k], m->f1[k]);

    fprintf(out, "\nConfusion matrix (rows: true result, columns: predicted):\n\n| true \\ predicted | H | D | A |\n|---|---|---|---|\n");

    for (int a = 0; a < ML_CLASSES; a++)
        fprintf(out, "| %c | %zu | %zu | %zu |\n", ml_class_letter(a), m->confusion[a][0], m->confusion[a][1], m->confusion[a][2]);

    fprintf(out, "\n");
}

static void comparison_table(FILE *out, const MlMetrics *model, const MlMetrics *home, const MlMetrics *prior, const MlMetrics *form)
{
    fprintf(out, "| predictor | accuracy | macro-F1 | log loss | Brier |\n|---|---|---|---|---|\n");
    fprintf(out, "| **logistic regression** | %.1f%% | %.3f | %.4f | %.4f |\n", 100 * model->accuracy, model->macro_f1, model->log_loss, model->brier);
    fprintf(out, "| always home win | %.1f%% | %.3f | - | - |\n", 100 * home->accuracy, home->macro_f1);
    fprintf(out, "| class frequencies (prior) | %.1f%% | %.3f | %.4f | %.4f |\n", 100 * prior->accuracy, prior->macro_f1, prior->log_loss, prior->brier);
    fprintf(out, "| form heuristic (last-5 points) | %.1f%% | %.3f | - | - |\n\n", 100 * form->accuracy, form->macro_f1);
}

static void season_table(FILE *out, const MlData *data, const int *predicted)
{
    MlSeasonAccuracy seasons[64];
    size_t count = ml_accuracy_by_season(data->season, data->y, predicted, data->count, seasons, 64);

    fprintf(out, "| season | matches | accuracy |\n|---|---|---|\n");

    for (size_t s = 0; s < count; s++)
        fprintf(out, "| %d-%02d | %zu | %.1f%% |\n", seasons[s].season, (seasons[s].season + 1) % 100, seasons[s].n,
                100.0 * (double)seasons[s].correct / (double)seasons[s].n);

    fprintf(out, "\n");
}

static void calibration_table(FILE *out, const MlData *data, const double *proba)
{
    MlCalibrationBin bins[ML_CALIBRATION_BINS];
    ml_calibration_home(proba, data->y, data->count, bins);

    fprintf(out, "| predicted home-win probability | matches | mean predicted | observed home wins |\n|---|---|---|---|\n");

    for (int b = 0; b < ML_CALIBRATION_BINS; b++)
    {
        if (bins[b].n == 0)
            continue;

        fprintf(out, "| %.1f-%.1f | %zu | %.3f | %.3f |\n", b / 10.0, (b + 1) / 10.0, bins[b].n, bins[b].mean_predicted, bins[b].observed);
    }

    fprintf(out, "\n");
}

static void write_report(FILE *out, const char *features_path, const MlData parts[SPLIT_COUNT], const MlLoadReport *load, const MlExperiment *r)
{
    fprintf(out, "# Model report (logistic regression, features version 1)\n\n");
    fprintf(out, "- Features: `%s` (%zu rows, %zu usable, %zu excluded for too little history)\n", features_path, load->rows_read, load->usable, load->excluded);
    fprintf(out, "- Rows: train %zu, validation %zu, test %zu (usable rows, chronological split by season)\n",
            parts[SPLIT_TRAIN].count, parts[SPLIT_VALIDATION].count, parts[SPLIT_TEST].count);
    fprintf(out, "- Mode: %s\n\n", r->final ? "FINAL (refit on train + validation, test evaluated once)"
                                           : "TUNING (the test set was NOT used)");

    fprintf(out, "## Choosing lambda (train on train, measure on validation)\n\n");
    fprintf(out, "| lambda | train log loss | validation log loss | validation accuracy | validation macro-F1 | iterations | converged |\n|---|---|---|---|---|---|---|\n");

    for (size_t g = 0; g < r->grid_count; g++)
    {
        const MlGridEntry *e = &r->grid[g];
        fprintf(out, "| %g%s | %.4f | %.4f | %.1f%% | %.3f | %d | %s |\n", e->lambda, g == r->chosen ? " **(chosen)**" : "", e->train_log_loss,
                e->validation_log_loss, 100 * e->validation_accuracy, e->validation_macro_f1, e->iterations, e->converged ? "yes" : "no (stopped at the iteration limit)");
    }

    fprintf(out, "\nThe lambda with the lowest validation log loss is chosen (log loss rewards honest probabilities).\n\n");

    fprintf(out, "## Validation set (model trained on the training set only)\n\n");
    comparison_table(out, &r->validation, &r->baseline_home[0], &r->baseline_prior[0], &r->baseline_form[0]);
    metrics_table(out, "Logistic regression on validation", &r->validation);
    fprintf(out, "Accuracy per validation season:\n\n");
    season_table(out, &parts[SPLIT_VALIDATION], r->validation_predicted);
    fprintf(out, "Calibration on validation:\n\n");
    calibration_table(out, &parts[SPLIT_VALIDATION], r->validation_proba);

    fprintf(out, "Class frequencies of the training set: H %.1f%%, D %.1f%%, A %.1f%%.\n\n", 100 * r->prior[0][0], 100 * r->prior[0][1], 100 * r->prior[0][2]);

    if (!r->test_evaluated)
    {
        fprintf(out, "## Test set\n\nNot evaluated. Run with `--final` once the model design is frozen.\n");
        return;
    }

    fprintf(out, "## TEST set (final model: train + validation, lambda %g)\n\n", r->model.lambda);
    comparison_table(out, &r->test, &r->baseline_home[1], &r->baseline_prior[1], &r->baseline_form[1]);
    metrics_table(out, "Logistic regression on test", &r->test);
    fprintf(out, "Accuracy per test season:\n\n");
    season_table(out, &parts[SPLIT_TEST], r->test_predicted);
    fprintf(out, "Calibration on test:\n\n");
    calibration_table(out, &parts[SPLIT_TEST], r->test_proba);
    fprintf(out, "On its own training rows (train + validation) the final model reaches accuracy %.1f%%, log loss %.4f.\n", 100 * r->fit_set.accuracy, r->fit_set.log_loss);
}

int main(int argc, char **argv)
{
    const char *features_path = NULL, *model_path = NULL, *report_path = NULL;
    bool final = false;

    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--final") == 0)
            final = true;
        else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc)
            model_path = argv[++i];
        else if (strcmp(argv[i], "--report") == 0 && i + 1 < argc)
            report_path = argv[++i];
        else if (argv[i][0] != '-' && features_path == NULL)
            features_path = argv[i];
        else
        {
            fprintf(stderr, "Usage: %s FEATURES_CSV [--final] [--model MODEL_TXT] [--report REPORT_MD]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (features_path == NULL)
    {
        fprintf(stderr, "Usage: %s FEATURES_CSV [--final] [--model MODEL_TXT] [--report REPORT_MD]\n", argv[0]);
        return EXIT_FAILURE;
    }

    if ((model_path != NULL && strcmp(model_path, features_path) == 0) || (report_path != NULL && strcmp(report_path, features_path) == 0) ||
        (model_path != NULL && report_path != NULL && strcmp(model_path, report_path) == 0))
    {
        fprintf(stderr, "The features, the model and the report must be different files.\n");
        return EXIT_FAILURE;
    }

    MlData parts[SPLIT_COUNT];
    MlLoadReport load;
    char error[300];

    if (ml_load_features(features_path, parts, &load, error, sizeof error) != 0)
    {
        fprintf(stderr, "Cannot read %s: %s\n", features_path, error);
        return EXIT_FAILURE;
    }

    MlPipelineOptions options = ml_default_pipeline_options();
    MlExperiment result;

    if (ml_run_experiment(parts, final, &options, &result, error, sizeof error) != 0)
    {
        fprintf(stderr, "Training failed: %s\n", error);
        ml_data_free_all(parts);
        return EXIT_FAILURE;
    }

    write_report(stdout, features_path, parts, &load, &result);

    int status = EXIT_SUCCESS;

    if (report_path != NULL)
    {
        FILE *f = fopen(report_path, "wb");

        if (f == NULL)
        {
            fprintf(stderr, "Cannot create %s\n", report_path);
            status = EXIT_FAILURE;
        }
        else
        {
            write_report(f, features_path, parts, &load, &result);

            if (fclose(f) != 0)
            {
                fprintf(stderr, "Could not write %s\n", report_path);
                status = EXIT_FAILURE;
            }
        }
    }

    if (model_path != NULL)
    {
        if (ml_model_save(model_path, &result.model, error, sizeof error) != 0)
        {
            fprintf(stderr, "%s\n", error);
            status = EXIT_FAILURE;
        }
        else
        {
            fprintf(stderr, "Model saved to %s (trained on: %s)\n", model_path, result.model.trained_on);
        }
    }

    ml_experiment_free(&result);
    ml_data_free_all(parts);
    return status;
}