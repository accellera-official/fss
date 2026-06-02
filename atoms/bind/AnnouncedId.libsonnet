{
  qname:       'bind::AnnouncedId',
  version:     1,
  wire:        'uint .size 8',
  description: 'The FSS carrier id the sender will use on the data path.  Written by the endpoint being bound; read by its peer during discovery.',
  mutable_by:  'initiator',
  read_by:     'target',
  phase:       'bind',
}
