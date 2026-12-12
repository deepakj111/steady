/*
 * ai_model.h - the neural tremor predictor's runtime: input window and a
 * small multilayer perceptron with weights compiled in (model_weights.h).
 *
 * Input:  the last 48 decimated angle samples of one axis (384 ms),
 *         normalised by the window's own mean and standard deviation.
 * Output: the TRUE tremor angle 5, 10, ... 40 ms after the newest sample,
 *         scaled back by the same standard deviation.
 * The same network runs on both axes. No heap, fixed loops, about 15k
 * multiply-adds per call for both axes.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef STEADY_AI_MODEL_H
#define STEADY_AI_MODEL_H

#include <stdint.h>
#include "../common/steady_config.h"

typedef struct {
    float win[STEADY_AXES][STEADY_AI_WINDOW]; /* ring, oldest at pos */
    int pos;
    int filled;
} steady_ai_input_t;

void steady_ai_input_reset(steady_ai_input_t *in);
void steady_ai_input_push(steady_ai_input_t *in, const double dec[STEADY_AXES]);
int steady_ai_input_ready(const steady_ai_input_t *in);

/* Returns 0 on success, -1 if the window is not full or the output is not finite. */
int steady_ai_infer(const steady_ai_input_t *in, float pred[STEADY_AXES][STEADY_AI_NH]);

/* One axis, window oldest-first. Exposed for the parity test. */
int steady_ai_infer_axis(const float window[STEADY_AI_WINDOW], float out[STEADY_AI_NH]);

uint32_t steady_ai_model_id(void);
const char *steady_ai_model_name(void);
int steady_ai_model_trained(void);
float steady_ai_horizon_ms(int i);

#endif
