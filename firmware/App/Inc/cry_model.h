/* cry_model.h - the one place that chooses the classifier (build flag CRY_MODEL_STUB in platformio.ini). */
#ifndef CRY_MODEL_H
#define CRY_MODEL_H

#if CRY_MODEL_STUB
#include "../CryStub/cry_detect.h"
#define CRY_MODEL_NAME "STUB (never detects a cry)"
#else
#include "../../../ml/export/cry_detect.h"
#if CRY_MODEL_UNTRAINED
#define CRY_MODEL_NAME "ml/export code with UNTRAINED weights - its results mean nothing"
#else
#define CRY_MODEL_NAME "trained model from ml/export"
#endif
#define CRY_MODEL_THRESHOLD CRY_THRESHOLD
#endif

/* The threshold built into cry_confirm_update(). The user's threshold is mapped onto it. */
#ifndef CRY_MODEL_THRESHOLD
#define CRY_MODEL_THRESHOLD 0.6f
#endif

#endif
