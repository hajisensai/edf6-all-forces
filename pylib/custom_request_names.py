"""Stable weapon IDs and the equipment-menu labels for customized vehicle requests."""

PREFIX = 'EDF6VC_CUSTOM_'
_NAMES = {
    'mech': {'EN': 'Custom Mech', 'SC': '自定义·机甲', 'CN': '自訂·機甲', 'JA': 'カスタム・コンバットフレーム', 'KR': '커스텀 전투 기체'},
    'vehicle': {'EN': 'Custom Ground Vehicle', 'SC': '自定义·地面载具', 'CN': '自訂·地面載具', 'JA': 'カスタム・地上車両', 'KR': '커스텀 지상 차량'},
    'crawler': {'EN': 'Custom Depth Crawler', 'SC': '自定义·深渊爬行战车', 'CN': '自訂·深淵爬行戰車', 'JA': 'カスタム・デプスクロウラー', 'KR': '커스텀 뎁스 크롤러'},
}


def weapon_id(template: str) -> str:
    return PREFIX + template.upper()


def display_name(lang: str, family: str) -> str:
    return _NAMES[family][lang.upper()]
