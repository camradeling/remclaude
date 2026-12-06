# Prettify plan

Address the flaws identified in the current Remai client before resuming the [voice input plan](voice-prompts.md). The starting point is commit `7462f74` on `master`.

## Issue list

1. Give **Mic** and **Send** matching, larger touch targets with rounded corners and a shared dark palette.
2. Style the voice input dialog, buttons, and dropdowns to match the chat. Keep the language list within the dialog's horizontal margins, including on narrow screens.
3. Replace the single-line prompt field with a reusable multiline editor. Grow the editor automatically up to 30 percent of the window height and scroll longer drafts. Enter inserts a newline, and Ctrl+Enter or **Send** submits the draft. The same behavior applies to typed and transcribed text.
4. Put the session title on its own top row. Group Sessions, the profile switcher, and Settings in a second row with larger tap targets.
5. Keep quick touch swipes in the transcript for scrolling. A long press selects text and opens **Copy** and **Select all**.
6. Show a right-side scroll control with up and down buttons and a draggable position bar while the transcript scrolls. Hide it shortly after scrolling stops.

## Work phases

1. Check the reported issues in the composer and voice input dialog.
2. Implement each fix on the `prettify` branch and check it through the normal client workflow.
3. Verify the fixes on the affected platforms and check the existing text and voice prompt workflows before merging.

Resume the voice input plan after the fixes have been reviewed.
