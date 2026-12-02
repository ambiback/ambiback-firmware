#ifndef camdetect_h
#define camdetect_h

/* Automatic detection of the TV corners: lights the LED sides one after the other and
   measures the difference images with the camera (see tvdetect.h). */

#define CAMDETECT_IDLE 0
#define CAMDETECT_RUNNING 1
#define CAMDETECT_OK 2
#define CAMDETECT_FAILED 3

/* Any task: start the detection. Returns NULL or the reason why it cannot start. */
const char* camDetectStart(void);
/* Any task: current state and message for the user */
int camDetectState(void);
const char* camDetectMessage(void);

/* TaskCam only */
bool camDetectRequested(void);
void camDetectRun(void);

#endif
