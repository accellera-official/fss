{
  qname:            'sim::EventCode',
  version:          1,
  wire:             'uint .size 4',
  description:      'Phase or time-advance event.  Single-carrier request/response semantics.  Multi-message phase choreography (cross-carrier ordering, time-grant negotiation) is design-pending.',
  default_encoding: { Bound: 0, Elaborated: 1, Started: 2, Paused: 3, Resumed: 4, Stopped: 5, AdvanceTime: 6, EventBoundary: 7 },
  mutable_by:       'initiator',
  read_by:          'target',
  phase:            'request',
}
