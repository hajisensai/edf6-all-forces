"""Stable backing rows of the three player-customized vehicle-slot items."""
import ground_parts
import mech_parts
from custom_request_names import weapon_id

REQUESTS = (*mech_parts.REQUESTS, *ground_parts.REQUESTS)
BY_ID = {weapon_id(request.token): request for request in REQUESTS}
IDS = tuple(BY_ID)


def family_of(request: mech_parts.Request | ground_parts.Request) -> str:
    return 'mech' if isinstance(request, mech_parts.Request) else ground_parts.family_of(request)


def retired_id(cid: str) -> str:
    return 'EDF6VC_RETIRED_' + cid


_SLOTS = {name: cid for cid in IDS for name in (cid, retired_id(cid))}


def slot_of(row_id: str) -> str | None:
    return _SLOTS.get(row_id.upper())
