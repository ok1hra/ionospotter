/* ohf_fftw.h — the one lock around FFTW's planner in src/ohf.
 *
 * FFTW's planner is not thread-safe (fftw_execute_dft on new arrays is):
 * ionospotter-ohfd plans the bursts' FFTs on its main thread (ohf_demod.c)
 * and OHFD's on its own (ohf_deep.c) — every plan made or destroyed in
 * src/ohf takes this lock, or the two planners corrupt each other's heap
 * (ASan: a double free inside fftw_mkplan_d, 2026-12-20).
 *
 * Copyright (C) 2026 Dan Pech OK1HRA. Part of IonoSpotter. GPL-3.0-or-later.
 */
#ifndef OHF_FFTW_H
#define OHF_FFTW_H

void ohf_fftw_lock(void);
void ohf_fftw_unlock(void);

#endif
