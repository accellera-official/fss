{
  qname:       'sim::Time',
  version:     1,
  wire:        'uint .size 8',
  description: 'Absolute simulation time in femtoseconds.  Relevant for AdvanceTime and EventBoundary events; ignored otherwise.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
