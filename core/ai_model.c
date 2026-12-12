/*
 * ai_model.c - see ai_model.h.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "ai_model.h"
#include "model_weights.h"
#include <math.h>
#include <string.h>

#if STEADY_MODEL_IN != STEADY_AI_WINDOW || STEADY_MODEL_OUT != STEADY_AI_NH
#error "model_weights.h does not match the AI contract in steady_config.h"
#endif

void steady_ai_input_reset(steady_ai_input_t *in)
{
    memset(in, 0, sizeof *in);
}

void steady_ai_input_push(steady_ai_input_t *in, const double dec[STEADY_AXES])
{
    for (int a = 0; a < STEADY_AXES; a++)
        in->win[a][in->pos] = (float)dec[a];
    in->pos = (in->pos + 1) % STEADY_AI_WINDOW;
    if (in->filled < STEADY_AI_WINDOW)
        in->filled++;
}

int steady_ai_input_ready(const steady_ai_input_t *in)
{
    return in->filled == STEADY_AI_WINDOW;
}

int steady_ai_infer_axis(const float window[STEADY_AI_WINDOW], float out[STEADY_AI_NH])
{
    float x[STEADY_MODEL_IN], h1[STEADY_MODEL_H1], h2[STEADY_MODEL_H2];
    double mean = 0.0, var = 0.0;
    for (int i = 0; i < STEADY_MODEL_IN; i++)
        mean += window[i];
    mean /= STEADY_MODEL_IN;
    for (int i = 0; i < STEADY_MODEL_IN; i++) {
        double d = window[i] - mean;
        var += d * d;
    }
    float sd = (float)sqrt(var / STEADY_MODEL_IN) + STEADY_MODEL_NORM_EPS;
    for (int i = 0; i < STEADY_MODEL_IN; i++)
        x[i] = (float)((window[i] - mean) / sd);

    for (int j = 0; j < STEADY_MODEL_H1; j++) {
        float acc = STEADY_B1[j];
        for (int i = 0; i < STEADY_MODEL_IN; i++)
            acc += STEADY_W1[j][i] * x[i];
        h1[j] = acc > 0.0f ? acc : 0.0f;
    }
    for (int j = 0; j < STEADY_MODEL_H2; j++) {
        float acc = STEADY_B2[j];
        for (int i = 0; i < STEADY_MODEL_H1; i++)
            acc += STEADY_W2[j][i] * h1[i];
        h2[j] = acc > 0.0f ? acc : 0.0f;
    }
    for (int j = 0; j < STEADY_MODEL_OUT; j++) {
        float acc = STEADY_B3[j];
        for (int i = 0; i < STEADY_MODEL_H2; i++)
            acc += STEADY_W3[j][i] * h2[i];
        out[j] = acc * sd;
        if (!isfinite(out[j]))
            return -1;
    }
    return 0;
}

int steady_ai_infer(const steady_ai_input_t *in, float pred[STEADY_AXES][STEADY_AI_NH])
{
    if (!steady_ai_input_ready(in))
        return -1;
    float w[STEADY_AI_WINDOW];
    for (int a = 0; a < STEADY_AXES; a++) {
        for (int i = 0; i < STEADY_AI_WINDOW; i++)   /* unroll ring, oldest first */
            w[i] = in->win[a][(in->pos + i) % STEADY_AI_WINDOW];
        if (steady_ai_infer_axis(w, pred[a]) != 0)
            return -1;
    }
    return 0;
}

uint32_t steady_ai_model_id(void) { return STEADY_MODEL_ID; }
const char *steady_ai_model_name(void) { return STEADY_MODEL_NAME; }
int steady_ai_model_trained(void) { return STEADY_MODEL_TRAINED; }
float steady_ai_horizon_ms(int i) { return STEADY_AI_H0_MS + STEADY_AI_HSTEP_MS * (float)i; }
