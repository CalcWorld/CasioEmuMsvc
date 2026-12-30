"""The platforms array selects build targets for native plugin manifests."""


def supports_platform(manifest, platform):
    platforms = manifest.get("platforms")
    if not isinstance(platforms, list) or not all(isinstance(item, str) for item in platforms):
        raise ValueError(f"platforms must be an array of platform names: {manifest.get('id', '')}")
    return platform in platforms
