#ifndef CAMTASK_H
#define CAMTASK_H

#include <stdint.h>

/* Cam task: capture loop and task lifecycle.
   Implemented in camprocessor.cpp so builds that do not compile a separate
   camtask.cpp (e.g. USBFlasher sketch copy) still link. */

void CamTask_Start(void);
void CamTask_Delete(void);
/* Average times of the last second in us: waiting for the picture, decoding with sector colors, whole frame */
void CamTask_GetTimes(uint32_t* puCaptureUs, uint32_t* puDecodeUs, uint32_t* puFrameUs);

#endif
