/* The C forward pass must reproduce PyTorch's logits within 1e-4 on 50 DS2 beats. */
#include <math.h>

#include "../core/cnn.h"
#include "check.h"
#include "golden_vectors.h"

int main(void)
{
    static cnn_ws_t ws;
    float logits[CNN_CLASSES];
    float worst = 0.0f, worst_prep = 0.0f;
    int argmax_match = 1;

    for (int i = 0; i < GOLDEN_N; i++) {
        int c = cnn_forward(&ws, golden_in[i], logits);
        int ref = 0;
        for (int k = 0; k < CNN_CLASSES; k++) {
            float d = fabsf(logits[k] - golden_logits[i][k]);
            if (d > worst)
                worst = d;
            if (golden_logits[i][k] > golden_logits[i][ref])
                ref = k;
        }
        argmax_match &= c == ref;

        /* the C z-scoring of the raw window matches numpy's */
        float prep[CNN_IN];
        cnn_prepare(golden_raw[i], prep);
        for (int k = 0; k < CNN_IN; k++) {
            float d = fabsf(prep[k] - golden_in[i][k]);
            if (d > worst_prep)
                worst_prep = d;
        }
    }
    printf("cnn: max |logit diff| %.2e, max |input diff| %.2e over %d vectors\n", (double)worst,
           (double)worst_prep, GOLDEN_N);
    CHECK(worst < 1e-4f);
    CHECK(worst_prep < 1e-4f);
    CHECK(argmax_match);
    CHECK(cnn_class_name(2)[0] == 'V');
    CHECK(cnn_class_name(9)[0] == '?');
    CHECK_DONE("cnn_golden");
}
