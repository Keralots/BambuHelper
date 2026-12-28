# How to Send Diagnostics

If something in BambuHelper looks wrong (filament colors, AMS slots, temperatures,
anything), this short guide tells you how to capture a diagnostic dump and email
it for analysis.

## Windows users (recommended path)

**1.** Download [`BambuHelper-CompanionTool.exe`](BambuHelper-CompanionTool.exe)
   from this folder to your Desktop or any folder you can find.

   First time only: Windows may show "Windows protected your PC". Click **More info**,
   then **Run anyway**. This is normal for unsigned tools. To be sure you have the
   real file, compare its checksum first - see [Troubleshooting](#troubleshooting).

**2.** Double-click the exe. An app window opens - no terminal, no commands.

**3.** On the **Set up a device** page, pick your printer first:

  - **Cloud** - type your Bambu Lab email, enter the code Bambu mails you, then
    choose your printer from the list. A password works too, on accounts
    without an authenticator app
  - **LAN** - enter the printer's IP, Access Code, and Serial Number
    (all visible on the printer LCD under Settings)

  Nothing needs to be sent to BambuHelper - picking the printer is enough.

**4.** Go to the **Diagnostic** page in the left sidebar. The **Run diagnostic**
   button stays greyed out until step 3 is done.

**5.** Click **Run diagnostic** and wait about 30 seconds. The output appears
   live as it runs.

**6.** Click **Save pushall dump**, pick a folder you can find, and email the
   file to **keralots@gmail.com** with a short note about what looks wrong.

That's it.

> Prefer the old terminal version? It is still in the same exe - run
> `BambuHelper-CompanionTool.exe --cli` from a command prompt.

## Mac / Linux users (manual path)

No exe is published for these platforms. Use Python instead - you get the same
interface, in your browser.

```
pip install -r tools/companion/requirements.txt
python tools/companion/bambu_companion.py
```

Then follow steps 3-6 from the Windows section above.

`pywebview` is optional. Without it the app opens in your default browser
instead of its own window; everything else is identical. For the terminal
version, run `python tools/bambu_diag.py`.

## Cloud login fails with "HTTP 403"

Bambu's servers refused the request. Repeated attempts can cause that, so wait a
few minutes before trying again. Use the **Email code** option - accounts with an
authenticator app cannot sign in with a password here. If it keeps happening, use
LAN mode, which needs no account.

## Privacy note

- Your password is never saved or sent anywhere except to Bambu Lab's own login server.
- `pushall_dump.json` contains your printer's serial number and current state. It does
  **not** contain your password or cloud token. You can open it in any text editor to
  inspect it before sending.

## Troubleshooting

- **"Windows protected your PC":** click **More info** then **Run anyway**. The exe is
  unsigned because code signing certificates cost money; this is expected.
- **Is this the real file?** In PowerShell run
  `Get-FileHash .\BambuHelper-CompanionTool.exe` and compare the result with
  [`BambuHelper-CompanionTool.exe.sha256`](BambuHelper-CompanionTool.exe.sha256) in this
  folder. Do not run a file that does not match.
- **Antivirus blocks the exe:** leave the protection on and run the tool from source
  instead - the Python path above works on Windows too.
- **The window is blank or never appears:** on Windows 10 the app needs Microsoft's
  Edge WebView2 runtime. Install it, or run the exe with `--browser` to use your
  normal browser instead.
- **LAN mode "TCP fail":** printer and computer must be on the same WiFi/network, and
  the printer IP must be correct. LAN Only Mode is not required on current firmware; on
  older firmware, update the printer first.
- **Cloud login fails:** check the email address and the region, and look for the code in
  your spam folder.

## What the Companion Tool also does

The **Set up a device** page configures your BambuHelper over WiFi without typing
serials and tokens by hand. It can scan your network to find the device, so you
don't need to read its IP off the screen. That page is for first-time setup,
not diagnostics.
