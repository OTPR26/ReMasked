# Discord Rich Presence

Rich Presence lets people on Discord see what you're doing in Majora ReMasked.
It's off by default. You'll need the Discord desktop app and a Discord
Application ID. The web client can't connect to ReMasked.

## Set up Discord

1. Open the [Discord Developer Portal](https://discord.com/developers/applications)
   and select **New Application**. Name it **Majora ReMasked**. Discord shows
   this name on your profile.
2. Under **General Information**, copy the **Application ID**. You don't need
   a bot, token, or client secret.
3. In the Discord desktop app, open **User Settings → Activity Privacy** and
   allow Discord to share your activity.

## Enable Rich Presence

Open **Settings → Discord Rich Presence** in the launcher or in-game menu.
Paste the Application ID, click outside the field, and turn on **Enable Rich
Presence**. Choose whether to share your location, in-game day and time,
hearts and rupees, and elapsed session time.

Check your Discord profile. The launcher shows **Main menu**. After you select
a save, the status can show a location and time, such as **South Clock Town •
Final Day • 18:30**. If ReMasked can't identify the game state, it shows
**Game running**. Session time includes pauses.

Returning to the launcher restores **Main menu**. To clear the activity,
turn off **Enable Rich Presence** or quit ReMasked.

## Add artwork (optional)

In your Discord application, open **Rich Presence → Art Assets**. Upload
square PNGs you have permission to use (ideally 1024 × 1024). Use these keys
without the `.png` extension:

| Asset key | Image |
| --- | --- |
| `majora_remasked` | Main artwork |
| `link_human` | Human Link |
| `link_deku` | Deku Link |
| `link_goron` | Goron Link |
| `link_zora` | Zora Link |
| `link_fierce_deity` | Fierce Deity Link |

Discord hosts the images separately from the application icon. New artwork
may take time to appear. Hover over the large image for hearts and rupees
when enabled, or the small image for Link's form.

## Troubleshooting

- Allow at least 15 seconds between status changes. Brief states may be skipped.
- If nothing appears, check the Application ID and Discord's activity privacy
  settings. ReMasked reconnects automatically if you restart Discord.
- On Linux, run both apps as the same user. ReMasked checks the standard
  Discord sockets and the Flatpak directory `$XDG_RUNTIME_DIR/app/com.discordapp.Discord/`.
  Wayland and X11 use the same connection.
