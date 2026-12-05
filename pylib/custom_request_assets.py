"""Build the weapon and vehicle resources of a dedicated vehicle-slot request."""
from collections.abc import Callable

import dsgo
import ground_parts
import mech_parts
from custom_request_names import display_name, weapon_id


def build(request: mech_parts.Request | ground_parts.Request,
          stock_read: Callable[[str], bytes]) -> dict[str, bytes]:
    family = 'mech' if isinstance(request, mech_parts.Request) else ground_parts.family_of(request)
    weapon = dsgo.parse(stock_read('WEAPON/' + request.file))
    delivery = weapon.root.get('Ammo_CustomParameter').items[4]
    original = delivery.items[2]
    if not isinstance(original, str) or original.lower() != 'app:/object/' + request.vehicle.lower():
        raise ValueError(f'{request.file}: unexpected vehicle path {original!r}')

    # The native transporter reads the vehicle from this slot. The same reference in
    # the resource list must preload the marked object before the transport is created.
    alias = 'EDF6VC_OWN_' + request.token.upper() + '.SGO'
    alias_path = 'app:/object/' + alias.lower()
    delivery.items[2] = alias_path
    resources = weapon.root.get('resource').items
    found = False
    for index, value in enumerate(resources):
        if isinstance(value, str) and value.casefold() == original.casefold():
            resources[index] = alias_path
            found = True
    if not found:
        raise ValueError(f'{request.file}: vehicle missing from preload list')

    for lang in ('EN', 'SC', 'CN', 'JA', 'KR'):
        weapon.root.set('name.' + lang.lower(), display_name(lang, family))

    # Keep the original vehicle bytes, including its own model/animation references.
    # Only the new resource names are installed. The stock request never sees this path.
    return {
        'WEAPON/' + weapon_id(request.token) + '.SGO': dsgo.write(weapon),
        'OBJECT/' + alias: stock_read('OBJECT/' + request.vehicle),
    }
