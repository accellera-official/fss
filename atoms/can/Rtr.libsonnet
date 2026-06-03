{
  qname:          'can::Rtr',
  version:        1,
  wire:           'uint .size 1',
  allowed_values: { Data: 0, Remote: 1 },
  description:    'Remote transmission request: Data=0 (data frame), Remote=1 (remote frame).',
  mutable_by:     'initiator',
  read_by:        'target',
  phase:          'request',
}
