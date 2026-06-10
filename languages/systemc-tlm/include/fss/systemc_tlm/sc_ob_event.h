/*****************************************************************************
  Licensed to Accellera Systems Initiative Inc. (Accellera) under one or more
  contributor license agreements.  Accellera licenses this file to you under
  the Apache License, Version 2.0 (the "License"); you may not use this file
  except in compliance with the License.  You may obtain a copy of the License
  at http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
  WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  See the
  License for the specific language governing permissions and limitations
  under the License.
 *****************************************************************************/

/*
 * sc_ob_event.h — an "observable" event: it fires only when the simulator
 * ARRIVES at the notification time through its own activity (or there is later
 * activity that carries it there), and — unlike a plain sc_event::notify(delay),
 * which inserts a timed node and thereby FORCES the kernel to advance to that
 * time — it inserts no timed node, so it never drags time forward on its own.
 *
 * That is exactly what an UPPER time bound needs: arm it at t_upper and it fires
 * iff the kernel reaches t_upper, letting you stop there WITHOUT having scheduled
 * any work up to t_upper.  See core_protocols/time-sync.
 *
 * Original author: Mark Burton.  Vendored verbatim from psystemc
 * (src/sysc/utils/sc_ob_event.h); it depends ONLY on upstream Accellera SystemC
 * API (sc_register_stage_callback / SC_POST_UPDATE, sc_time_to_pending_activity,
 * sc_process_handle suspend/resume), so FSS needs no psystemc dependency to use
 * it.  Kept byte-faithful so it tracks the upstream proposal.
 */
#ifndef FSS_SYSTEMC_TLM_SC_OB_EVENT_H
#define FSS_SYSTEMC_TLM_SC_OB_EVENT_H

#include <systemc>

namespace sc_core {

class sc_ob_event : public sc_core::sc_module,
                    public sc_core::sc_event,
                    public sc_core::sc_stage_callback_if {

private:
  sc_core::sc_time m_scheduled;
  sc_core::sc_process_handle m_th;

  void future_events_notify_th() {
    while (true) {
      m_th.suspend();

      auto now = sc_core::sc_time_stamp();
      if (now >= m_scheduled) {
        sc_core::sc_event::notify();
      } else {
        sc_core::sc_event::notify(m_scheduled - now);
      }
    }
  }

public:
  sc_ob_event(const sc_core::sc_module_name &n =
                  sc_core::sc_gen_unique_name("sc_ob_event"))
      : sc_module(n), m_scheduled(sc_core::SC_ZERO_TIME) {
    SC_THREAD(future_events_notify_th);
    m_th = sc_core::sc_get_current_process_handle();
  }
  void notify() {
    sc_core::sc_event::notify();
    sc_core::sc_unregister_stage_callback(*this, sc_core::SC_POST_UPDATE);
  }
  void notify(double delay, sc_core::sc_time_unit unit) {
    notify(sc_core::sc_time(delay, unit));
  }
  void notify(sc_core::sc_time delay) {
    sc_core::sc_event::cancel();
    m_scheduled = sc_core::sc_time_stamp() + delay;
    sc_core::sc_register_stage_callback(*this, sc_core::SC_POST_UPDATE);
  }
  void cancel() {
    sc_core::sc_event::cancel();
    sc_core::sc_unregister_stage_callback(*this, sc_core::SC_POST_UPDATE);
  }
  void stage_callback(const sc_core::sc_stage &stage) override {
    (void)stage;
    sc_core::sc_time pending = sc_core::sc_time_stamp();
    if (sc_core::sc_pending_activity_at_future_time()) {
      pending += sc_core::sc_time_to_pending_activity();
    }
    if (pending >= m_scheduled) {
      m_th.resume();
      sc_core::sc_unregister_stage_callback(*this, sc_core::SC_POST_UPDATE);
    }
  }

  ~sc_ob_event() override {}
};

} // namespace sc_core

#endif // FSS_SYSTEMC_TLM_SC_OB_EVENT_H
