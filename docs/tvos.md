# Majora ReMasked for Apple TV

The tvOS target shares ReMasked's iOS application, settings, and patched Azahar core. It uses Azahar's FastInterp and Metal via MoltenVK. Touch and casting settings are specific to the handheld app. On Apple TV, a physical game controller handles gameplay and controller motion is the only gyro source.

## Build and sign locally

On a Mac with Xcode, its tvOS SDK, CMake, and Ninja, run the shared Apple build script from the root of the checkout:

```sh
REMASKED_APPLE_PLATFORM=tvos bash tools/mm3d/ios/build-ci.sh
```

It creates an unsigned `Majora-ReMasked-<version>-tvOS-arm64-Unsigned.ipa` under `artifacts`. Sign the app and its embedded frameworks for your paired Apple TV using your own development team and a provisioning profile for the app's bundle identifier. The unsigned build uses `org.remasked.majora.tvos`, local saves, and the five standard ReMasked Home Screen icon choices. The bundle includes no ROM, save files, optional texture packs, or iCloud configuration.

For the expanded HD texture cache on the 2026 Apple TV 4K running tvOS 27.3 or later, enable **Increased Memory Limit** for your app identifier and use a provisioning profile that grants it. Include the boolean entitlement from the bundled `tvos-memory.entitlements` when signing the app. The cache adjusts to the memory available to the running process. Older models keep their existing cache budgets.

## Transfer a cartridge from your Mac

Open the signed app once so it creates its data directory. Transfer a locally supplied decrypted cartridge to the paired Apple TV. Replace the device, app identifier, and file path with those for your installation:

```sh
xcrun devicectl device copy to \
  --device "$APPLE_TV_DEVICE" --domain-type appDataContainer \
  --domain-identifier "$APP_BUNDLE_ID" --source "$LOCAL_ROM" \
  --destination 'Library/Caches/Majora ReMasked/Import.cci'
```

Before importing, copy the verified Project Restoration inputs into
`Library/Caches/Majora ReMasked/restoration` in the same app container.
Use the v110 standard-aiming files listed in
`resources/mm3d/project-restoration/manifest.json`, with their directory structure intact.
ReMasked checks these inputs and prepares the single-screen layouts from the
cartridge on the Apple TV. USA Rev 1 and experimental European Rev 1 use separate
save directories. Select **Start game** to import the cartridge.

The Apple TV keeps a local recovery copy of its permanent save slots. A private
build signed with a CloudKit container can enable permanent save sync in
**Settings → Data**. This sync uses a separate CloudKit record for each cartridge
region. The iPhone build uses iCloud Drive.
