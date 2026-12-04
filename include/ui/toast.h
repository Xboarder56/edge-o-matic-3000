#ifndef __ui__toast_h
#define __ui__toast_h

#ifdef __cplusplus
extern "C" {
#endif

#include "u8g2.h"
#include "ui/ui.h"
#include "util/toast_state.h" // TOAST_MAX
#include <stdint.h>

/**
 * Toasts can be posted from any task. Each belongs to the task that posted it:
 *
 *  - Posting again from the same task replaces that task's toast. ui_toast_append(),
 *    ui_toast_set_progress(), ui_toast_on_close() and ui_toast_clear() act on the calling task's
 *    own toast, so call them from the task that posted it.
 *  - A toast never replaces another task's toast. It waits and is shown when that one has been
 *    dismissed or cleared (a blocking toast goes ahead of a dismissable one, which comes back
 *    afterwards). A message is therefore not lost because another task posted one after it.
 *
 * The rules are in util/toast_state.h.
 */

/**
 * @brief Adds a toast to the toasty queue.
 *
 * This will format and copy the string, so you can free up your buffer when you're done.
 *
 * @param fmt
 * @param ...
 */
void ui_toast(const char* fmt, ...);

/**
 * @brief Toast option for longer text fields. Your buffer, your problem.
 *
 * This will automatically word wrap as it renders, and allow the user to scroll the toast message.
 * This doesn't copy anything to an internal buffer, so you are responsible for the lifecycle of the
 * buffer passed.
 *
 * @param msg
 */
void ui_toast_multiline(const char* msg);

/**
 * @brief Appends text to the current toast.
 *
 * This will format and copy the string, so you can free up your buffer when you're done.
 *
 * @param fmt
 * @param ...
 */
void ui_toast_append(const char* fmt, ...);

/**
 * @brief This sets the progress of the current toast, or an indeterminate bar.
 *
 * If the current toast does not have a progress bar attached, this will append one.
 *
 * @param progress The current progress value
 * @param max The maximum target value, or 0 for indeterminate progress
 */
void ui_toast_set_progress(int progress, int max);

/**
 * @brief Adds a toast to the toasty queue which cannot be dismissed. Renders immediately.
 *
 * This will format and copy the string, so you can free up your buffer when you're done.
 * This forces a rerender in the current task to display the toast immediately.
 *
 * @param fmt
 * @param ...
 */
void ui_toast_blocking(const char* fmt, ...);

/**
 * @brief Assign a callback for to call when closing this toast.
 *
 * @param cb Callback.
 * @param arg Argument to give that callback aren't I so generous?
 */
void ui_toast_on_close(void (*cb)(void*), void* arg);

/**
 * @brief Clears the calling task's toast (shown or waiting), without running its on_close.
 *
 * Another task's toast stays. To take the toast on screen away for the user, whoever posted it,
 * use ui_toast_dismiss().
 */
void ui_toast_clear(void);

/**
 * @brief The user dismisses the toast on screen: runs its on_close, removes it, and shows the
 * next waiting toast if there is one.
 */
void ui_toast_dismiss(void);

/**
 * @brief Runs the on_close of the toast on screen without removing it. ui_toast_dismiss() does
 * both; this is kept for callers that close in two steps.
 */
void ui_toast_handle_close(void);

/**
 * @brief Renders the current toast, if one should be shown.
 */
void ui_toast_render(void);

/**
 * @brief Scrolls the currently active toast.
 *
 * @param delta
 * @return ui_render_flag_t
 */
ui_render_flag_t ui_toast_scroll(int delta);

/**
 * @brief Checks if a toast is currently active and rendering.
 *
 * @return 1 Toast present
 * @return 0 Toast not present obviously why do we document booleans
 */
int ui_toast_is_active(void);

/**
 * @brief Checks if a toast can be dismissed by the user.
 *
 * @return 1 Button press can dismiss a toast.
 * @return 0 Toast can only be dismissed by code.
 */
int ui_toast_is_dismissable(void);

/**
 * @brief Draws the toast frame and shadow, useful for creating other dialog boxes, like inputs.
 *
 * @param d
 * @param margin
 * @param start_x
 * @param start_y
 */
void ui_toast_draw_frame(
    u8g2_t* d, uint8_t margin, uint8_t start_x, uint8_t start_y, uint8_t height
);

/**
 * @brief Returns the current toast string, if one is set.
 *
 * This will return either the internal buffer for a normal toast, or the multiline buffer for
 * a multiline toast.
 *
 * @return const char* Will be an empty string if no toast is set.
 */
const char* ui_toast_get_str(void);

#ifdef __cplusplus
}
#endif

#endif
