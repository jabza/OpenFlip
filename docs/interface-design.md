# OpenFlip interface review

Open the [local prototype](../simulator/design/index.html) directly in Edge or Chrome. The screen picker jumps to any of 18 starting points. On narrow screens it becomes a dropdown. The keypad works with a mouse or touch, and the guide beside the phone changes with the screen. The unmarked centre key corresponds to **Enter** on a computer.

## First run

Open [First run](../simulator/design/index.html?setup) or visit [the local setup preview](http://127.0.0.1:2720/design/?setup) if the design server is running. Use **Up** or **Down** to choose **Set up Wi-Fi** or **Start offline**. Press the centre key or tap the choice directly. The **right softkey** opens Home immediately.

Choose a sample network with Up, Down and Enter. Press **# twice** for number mode, enter the demo password **27202720** and press **Enter** to join. Press Enter again to open Home. Use only the sample password. The preview keeps one match flag per committed character and discards it when you leave the password screen.

After choosing **Set up Wi-Fi**, the first row is **Scan QR code**. The same viewfinder is available under **Tools → QR scanner**. Opening it starts a simulated scan automatically. The result shows the sample network name, Studio. Joining requires a separate **Join network** confirmation. Back cancels and Rescan starts over. Closing the flip, taking a call or hiding the tab stops an active scan. It restarts when the viewfinder becomes visible again. The illustration contains no credentials. The preview never accesses a camera or decodes real codes.

The list also includes Studio, Workshop and Garden. **Enter manually** opens the network name field. Type any of these sample names and press Enter to continue to the password field.

The **left softkey** goes back. From the network list it returns to Welcome. In the password field it cancels entry. The **right softkey** rescans on the list and deletes in the password field. Try a different eight-digit demo number to see Retry and Rescan. No device settings or credentials are used.

Tap a number repeatedly for a letter. Press Right or wait 750 ms to commit it. **Hold any number key for half a second** to enter its digit once without switching modes. This works in passwords, searches and replies on the phone keypad and computer keyboard. During setup, **#** cycles through abc, ABC and 123, and **\*** opens the symbol picker.

The Welcome screen uses the solid 4× signature and the OpenFlip Ink bitmap wordmark at 2×. The highlighted row shows the current action. The 140 ms entrance and highlight transitions respect reduced motion.

The preview uses the project's theme palette, Matrix clock, VT323 type and Tools order. Wi-Fi and QR scanner sit between Browser and Themes. The main display renders at 240 × 320 and the cover at 240 × 240. Larger viewports magnify the phone for inspection. Switching themes in the review panel keeps the current task open.

## Try the flows

Press **Q** for the left softkey and **E** for the right, or tap the softkey labels. **F1** and **F2** also work, including in searches and replies where Q and E type letters. **Backspace** deletes a character in a field and goes back when the field is empty. Outside an editor, it goes back one screen.

| Screen | Interaction |
| --- | --- |
| Home | Press Enter or Q for Tools, Left for Messages, Right for Contacts, Up for Themes or E for Camera. Type a number to dial. |
| Wi-Fi | Press Down for Studio, Enter to inspect and Enter again to join the sample network. Reopen it to disconnect. The first row toggles Wi-Fi. |
| Browser | Type a search immediately, or press Down to focus Wikipedia. Press Right for YouTube and Up to return to the address field. Enter opens the selected item. |
| Wikipedia | Press Right to search the local library. Type Moon, Earth or Sun. Enter shows matches and Enter opens the selection. |
| WhatsApp | Select Try demo to review the chat list. Open a thread, select Reply and enter a sample message. |
| Messages | Choose a conversation and select Reply. Use the phone keypad for multi-tap or type on the PC. The left softkey cancels an edit and keeps the demo draft. |
| Contacts and Recents | Open a contact to choose Call or Message. End a sample call with Esc and inspect Recents. |
| Interruptions | Use Incoming call or I. Press F to close or reopen the phone, A to answer and Esc to end the call. When typing, use the on-screen controls for shortcuts that have letters. |

Everything in this review stays in memory. Reset clears the demo. The saved articles are short local examples. Wi-Fi, calls, camera, messaging, account linking and rides use sample data. No credentials, external pages or hardware are required. For handset evidence see the [WebKit RAM trial](web-handset-trial.md).

## Browser controls

The [Browser preview](../simulator/design/index.html#Browser) uses 240 × 304 pixels for page content below the hostname. Search for Moon, Earth or Sun. The Wikipedia shortcut opens a sample article and YouTube opens an offline placeholder. The [handset start page](../native/web/browser-start.html) waits for an explicit selection before navigating to Wikipedia, mobile YouTube, a valid HTTPS address or a DuckDuckGo HTML search.

On sample pages, the D-pad moves focus between links in the chosen direction. Press **Enter** to follow a link. **2** and **8** scroll up and down. **4** and **6** scroll left and right on wide content. Scrolling preserves link focus. The left softkey goes back through history and the right opens Search. In the review, Esc pauses the article in Tools. Reopen the same app within 15 seconds to resume.

In the address field, the keypad types instead of scrolling. **#** changes case, **1** and **\*** cycle punctuation, and holding a digit enters its number. Use F1 and F2 for the softkeys while typing on a computer.

## Check the review

With local Edge and `playwright-core` available, run `node tests/design-review.cjs`. The test opens the files directly, checks all three themes, exercises the interactive flows, and fails on unexpected network requests or browser errors. Run `node --test tests/browser-start.test.js` to check handset destinations and invalid addresses without making any network requests.
