/* dcw4_enc_q8_generic.c — the DeepCW v2 narrow encoder in int8 on plain
 * arrays: the reference the vector ones are held to (gate dcw4-kernel).
 * Slower than float: nothing else runs it, the golden gate neither (generic
 * is float there). Built with -ffp-contract=off.
 * After Vojtěch Bubník OK1IAK's int8 recipe (subnoise, GPL-3.0-or-later).
 * Copyright (C) 2027 Dan Pech OK1HRA.
 * Part of IonoSpotter. GPL-3.0-or-later. */
#include "dcw4_cf.h"
#include "dcw4_int8.h"

#include "nn_v8_generic.h"
#include "nn_q8_generic.h"

#include "conformer.inc"
#define CF_ENCODE_Q8 dcw4_encode_q8_generic
#include "conformer_q8.inc"
