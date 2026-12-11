/* Advisory beat classifier: forward pass of the 1D CNN trained by ml/train.py.
 *
 *   Conv1d(1,16,7)-ReLU-MaxPool2 -> Conv1d(16,32,5)-ReLU-MaxPool2 -> Conv1d(32,32,5)-ReLU
 *   -> global average pool -> Linear(32,5)          classes: N S V F Q (AAMI)
 *
 * float32, no heap, no static state: the caller owns the workspace, so the function is
 * reentrant and its memory is fixed at compile time. Runs only in the AI process; nothing
 * on the safety path depends on it.
 */
#ifndef OTB_CNN_H
#define OTB_CNN_H

#include <stdint.h>

#define CNN_IN       256
#define CNN_CLASSES  5
#define CNN_L1_OUT   125   /* (256-7+1)/2 */
#define CNN_L2_OUT   60    /* (125-5+1)/2 */
#define CNN_L3_OUT   56    /* 60-5+1 */

typedef struct {
    float a1[16][CNN_L1_OUT];
    float a2[32][CNN_L2_OUT];
} cnn_ws_t;

/* Z-score a raw beat window (256 samples centred on R) into the model's input. */
void cnn_prepare(const int16_t raw[CNN_IN], float out[CNN_IN]);
/* Forward pass. Returns the argmax class index (0..4). */
int  cnn_forward(cnn_ws_t *ws, const float in[CNN_IN], float logits[CNN_CLASSES]);
const char *cnn_class_name(int c);

#endif
