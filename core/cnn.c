#include "cnn.h"

#include <math.h>

#include "model_weights.h"

static inline float relu(float x) { return x > 0.0f ? x : 0.0f; }

void cnn_prepare(const int16_t raw[CNN_IN], float out[CNN_IN])
{
    double sum = 0.0, sq = 0.0;
    for (int i = 0; i < CNN_IN; i++)
        sum += raw[i];
    double mean = sum / CNN_IN;
    for (int i = 0; i < CNN_IN; i++) {
        double d = raw[i] - mean;
        sq += d * d;
    }
    double sd = sqrt(sq / CNN_IN) + 1e-6;   /* population std, as numpy .std() */
    for (int i = 0; i < CNN_IN; i++)
        out[i] = (float)((raw[i] - mean) / sd);
}

int cnn_forward(cnn_ws_t *ws, const float in[CNN_IN], float logits[CNN_CLASSES])
{
    /* layer 1: conv(1->16, k7) + ReLU + maxpool2, fused */
    for (int o = 0; o < 16; o++) {
        for (int p = 0; p < CNN_L1_OUT; p++) {
            float best = 0.0f;
            for (int q = 0; q < 2; q++) {
                int t = 2 * p + q;
                float acc = cnn_b1[o];
                for (int k = 0; k < 7; k++)
                    acc += cnn_w1[o][0][k] * in[t + k];
                float r = relu(acc);
                if (q == 0 || r > best)
                    best = r;
            }
            ws->a1[o][p] = best;
        }
    }
    /* layer 2: conv(16->32, k5) + ReLU + maxpool2 (positions 0..119 of 121) */
    for (int o = 0; o < 32; o++) {
        for (int p = 0; p < CNN_L2_OUT; p++) {
            float best = 0.0f;
            for (int q = 0; q < 2; q++) {
                int t = 2 * p + q;
                float acc = cnn_b2[o];
                for (int i = 0; i < 16; i++)
                    for (int k = 0; k < 5; k++)
                        acc += cnn_w2[o][i][k] * ws->a1[i][t + k];
                float r = relu(acc);
                if (q == 0 || r > best)
                    best = r;
            }
            ws->a2[o][p] = best;
        }
    }
    /* layer 3: conv(32->32, k5) + ReLU + global average pool */
    float gap[32];
    for (int o = 0; o < 32; o++) {
        float s = 0.0f;
        for (int t = 0; t < CNN_L3_OUT; t++) {
            float acc = cnn_b3[o];
            for (int i = 0; i < 32; i++)
                for (int k = 0; k < 5; k++)
                    acc += cnn_w3[o][i][k] * ws->a2[i][t + k];
            s += relu(acc);
        }
        gap[o] = s / (float)CNN_L3_OUT;
    }
    /* classifier */
    int arg = 0;
    for (int c = 0; c < CNN_CLASSES; c++) {
        float acc = cnn_bf[c];
        for (int i = 0; i < 32; i++)
            acc += cnn_wf[c][i] * gap[i];
        logits[c] = acc;
        if (acc > logits[arg])
            arg = c;
    }
    return arg;
}

const char *cnn_class_name(int c)
{
    static const char *const n[CNN_CLASSES] = { "N", "S", "V", "F", "Q" };
    return c >= 0 && c < CNN_CLASSES ? n[c] : "?";
}
