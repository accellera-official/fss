{
  qname:       'can::DataLength',
  version:     1,
  wire:        'uint .size 2',
  description: 'Number of valid payload bytes in can::Data (0..8 for classic CAN).',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
