# Publishing LiteWall to the Microsoft Store

Individual developer accounts are **free** (registration fee waived), and for MSIX packages the Store hosts the
binary and **signs it for you**, so no code-signing certificate is needed.

## 1. One-time setup
1. Create an *Individual* developer account at <https://partner.microsoft.com/dashboard> (personal Microsoft account + ID verification).
2. **Reserve the app name** ("LiteWall" may already be taken — have 2–3 alternatives ready).
3. Open the product → **Product identity** and copy these three values:
   - `Package/Identity/Name`
   - `Package/Identity/Publisher` (looks like `CN=xxxxxxxx-xxxx-...`)
   - `Package/Properties/PublisherDisplayName`
4. In your GitHub repo: *Settings → Secrets and variables → Actions → Variables* → add
   `STORE_IDENTITY_NAME`, `STORE_PUBLISHER`, `STORE_PUBLISHER_DISPLAY_NAME`.

## 2. Build the package
Run **Actions → build → Run workflow** (or push a tag like `v1.1.0`). Download the `LiteWall-msix` artifact:
`LiteWall-x64.msix` (unsigned is fine for the Store).

Local test (Windows, Developer Mode on):
```powershell
# loose-file test: assemble the folder the workflow builds, then
Add-AppxPackage -Register .\pkg\AppxManifest.xml
```
Also run the **Windows App Certification Kit** (`appcert.exe`) on the .msix before submitting.

## 3. Submit
Partner Center → *Apps and games* → your app → **Start submission**:
- **Packages:** upload `LiteWall-x64.msix`.
- **Pricing:** Free. **Category:** Personalization. **Age rating:** complete the questionnaire (no violence, no online features).
- **Properties:** privacy policy URL → `https://github.com/YOUR_GITHUB_USERNAME/LiteWall/blob/main/docs/PRIVACY.md`
- **Store listing:** use the text below, add at least one screenshot (window + desktop with the wallpaper playing) and the logo.
- **Notes for certification** (paste):

> LiteWall is a Win32 desktop app (MSIX, `runFullTrust`). Full trust is required because it parents a video window
> behind the desktop icons (Progman/WorkerW) and uses the Windows Media Foundation media engine to render it.
> To test: launch the app, click "Select video", choose any MP4 (H.264). The video plays as the desktop wallpaper.
> Closing the window leaves the wallpaper running in the tray; use tray icon → Exit to quit.
> The optional startup task is disabled by default and can be enabled in Settings → Apps → Startup
> (the in-app "Startup settings" row opens that page). The app has no network access and collects no data.

### Listing text (copy/paste)
**Short description:** Lightweight live video wallpaper that uses the GPU and almost no CPU or memory.

**Description:**
LiteWall turns any video into your desktop wallpaper — without slowing your PC down.
• Hardware-accelerated playback using Windows' built-in media engine
• Tiny footprint, nothing running in the background loop
• Fill, Stretch or Fit — works with any video resolution
• Remembers your video and starts with Windows (optional)
• Pauses automatically for fullscreen apps, locked screen and Battery Saver
• No ads, no tracking, no network access

**Keywords:** live wallpaper, video wallpaper, animated wallpaper, desktop background, lightweight

## Things that can delay certification
- The app name is already taken or too similar to an existing product (e.g. other wallpaper apps).
- `runFullTrust` needs the justification above.
- Reviewers must be able to see the wallpaper — include clear test steps and a note that a video file must be chosen.
- Undocumented desktop behaviour (the `0x052C` Progman message) — other wallpaper apps in the Store use the same approach, but be ready to explain it.
- Keep screenshots honest: show real performance numbers only if you measured them.
