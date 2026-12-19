/* Pulls in the drm and sw screen-creation helpers for every driver that
 * meson enabled (GALLIUM_<DRIVER> defines come from the driver_* deps). */
#include "target-helpers/drm_helper.h"
#include "target-helpers/sw_helper.h"
