/* Keeps calibrations in flash. Two copies, so that losing power during a save
 * always leaves the previous one readable. */
#ifndef CAL_STORE_H
#define CAL_STORE_H

#include "cal.h"

typedef enum {
    CAL_STORE_OK,      /* newest valid copy loaded */
    CAL_STORE_BLANK,   /* never calibrated: defaults (mV) loaded */
    CAL_STORE_DAMAGED  /* something was saved but no copy is valid */
} cal_store_result_t;

cal_store_result_t cal_store_load(cal_image_t *img, const char *car);

/* Gives img the next sequence number, writes it over the older copy and reads
 * it back. The other copy is not touched. */
bool cal_store_save(cal_image_t *img);

#endif
