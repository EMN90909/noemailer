# SPDX-License-Identifier: MIT OR Apache-2.0
if __package__:
    from .delivery_queue import DeliveryQueue
else:
    from delivery_queue import DeliveryQueue

def open_queue(engine,location,**kwargs):
    if engine=="sqlite":
        return DeliveryQueue(location,**kwargs)
    if engine=="postgresql":
        if __package__:
            from .postgres_queue import PostgresQueue
        else:
            from postgres_queue import PostgresQueue
        return PostgresQueue(location,**kwargs)
    if engine=="noesql":
        raise NotImplementedError("NoeSQL v0.9.6 lacks qualified production BLOB capacity, remote TLS and atomic distributed claims")
    raise ValueError("unknown queue backend")
