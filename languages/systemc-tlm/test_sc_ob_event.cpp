/*
 * This file is part of fss
 * Copyright (c) Qualcomm Innovation Center, Inc. All Rights Reserved.
 * Author: Mark Burton
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * test_sc_ob_event.cpp — validate the observable event against the fetched
 * (upstream Accellera) SystemC, i.e. that FSS needs no psystemc for it.
 *
 * The defining property: an sc_ob_event armed at time T fires iff the kernel
 * REACHES T through its own activity, and NEVER forces time to T on its own
 * (unlike sc_event::notify(delay), which schedules a timed node).
 *
 * Scenario: the only activity is a single wait(150 ns).  Arm ob_lo at 100 ns
 * (inside the span 0..150) and ob_hi at 1000 ns (far beyond it).
 *   - ob_lo MUST fire, at exactly 100 ns (the kernel passes through it).
 *   - ob_hi MUST NOT fire, and the run MUST end at 150 ns — proving the armed
 *     event did not drag time out to 1000 ns.
 *
 * Overshoot scenario (the regression this primitive must NOT have): the only
 * activity is a single wait(60 ns), and a bound is armed at 50 ns — i.e. the
 * next pending activity (60 ns) lies PAST the bound.  A correct observable event
 * inserts a forcing node AT 50 ns so the kernel stops there; a broken one lets
 * the kernel time-jump straight to 60 ns and fires the bound 10 ns LATE.  We
 * assert the bound fires at exactly 50 ns (overshoot == 0).  This is the bug the
 * older sc_ob_event had against a stock (non-psystemc) kernel.
 */
#include "fss/systemc_tlm/sc_ob_event.h"
#include "fss/systemc_tlm/sc_sync_window.h"  /* compile-check: instantiate below */

#include <systemc>
#include <cstdio>

using namespace sc_core;

namespace {
bool   g_lo_fired = false;
bool   g_hi_fired = false;
double g_lo_ns    = -1.0;
double g_os_ns    = -1.0;   /* overshoot bound: time it actually fired at */

double now_ns() { return sc_time_stamp().to_seconds() * 1e9; }

SC_MODULE(tb) {
    sc_ob_event ob_lo, ob_hi;

    SC_CTOR(tb) : ob_lo("ob_lo"), ob_hi("ob_hi") {
        SC_THREAD(arm);
        SC_THREAD(driver);
        SC_THREAD(watch_lo);
        SC_THREAD(watch_hi);
    }
    void arm() {
        ob_lo.notify(sc_time(100, SC_NS));
        ob_hi.notify(sc_time(1000, SC_NS));
    }
    void driver() { wait(150, SC_NS); }   /* the only timed activity */
    void watch_lo() { while (true) { wait(ob_lo); g_lo_fired = true; g_lo_ns = now_ns(); } }
    void watch_hi() { while (true) { wait(ob_hi); g_hi_fired = true; } }
};

/* Overshoot harness: next activity (60 ns) is PAST the bound (50 ns). */
SC_MODULE(tb_os) {
    sc_ob_event ob;
    SC_CTOR(tb_os) : ob("ob_os") {
        SC_THREAD(arm);
        SC_THREAD(driver);
        SC_THREAD(watch);
    }
    void arm()    { ob.notify(sc_time(50, SC_NS)); }
    void driver() { wait(60, SC_NS); }     /* the only timed activity, past the bound */
    void watch()  { wait(ob); g_os_ns = now_ns(); }
};
} // namespace

int sc_main(int, char *[])
{
    /* Compile-check the vendored sc_sync_window against the fetched upstream
     * SystemC (it must instantiate; its threaded run is exercised by the binding
     * federation, not here — a suspended window OS-blocks sc_start). */
    static_assert(sizeof(sc_core::sc_sync_windowed<>) > 0, "sc_sync_window instantiates");

    tb t("tb");
    tb_os tos("tb_os");
    sc_start();
    double end = now_ns();

    bool ok = g_lo_fired && g_lo_ns > 99.0 && g_lo_ns < 101.0   /* fired at 100 ns */
              && !g_hi_fired                                     /* never fired     */
              && end > 149.0 && end < 151.0                      /* no forced advance */
              && g_os_ns > 49.0 && g_os_ns < 51.0;               /* bound at 50 ns, no overshoot */

    std::printf("%s: ob_lo=%d@%.0fns ob_hi=%d end=%.0fns ob_os=%.0fns\n",
                ok ? "SC_OB_EVENT PASS" : "SC_OB_EVENT FAIL",
                g_lo_fired, g_lo_ns, g_hi_fired, end, g_os_ns);
    return ok ? 0 : 1;
}
