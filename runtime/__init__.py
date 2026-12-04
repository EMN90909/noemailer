# SPDX-License-Identifier: MIT OR Apache-2.0
"""NoeMailer reference runtime; importing never opens a connection."""
from .smtp_transport import Attachment, Message, SMTPConfig, SMTPPool, compose
from .delivery_queue import DeliveryQueue
__all__ = ["Attachment","Message","SMTPConfig","SMTPPool","compose","DeliveryQueue"]
