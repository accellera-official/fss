{
  qname:       'can::Id',
  version:     1,
  wire:        'uint .size 4',
  description: 'CAN message identifier (11-bit standard or 29-bit extended, per can::Ide).',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'request',
}
