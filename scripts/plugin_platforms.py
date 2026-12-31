"""The platforms array declares supported native plugin platforms."""


def supports_platform(manifest, platform):
    platforms = manifest.get("platforms")
    if not isinstance(platforms, list) or not all(
            isinstance(item, str) and item in ("windows", "linux", "macos", "android") for item in platforms):
        raise ValueError(f"platforms must be an array of platform names (windows, linux, macos, android): {manifest.get('id', '')}")
    return platform in platforms
