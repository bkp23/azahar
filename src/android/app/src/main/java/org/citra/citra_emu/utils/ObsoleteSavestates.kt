// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

package org.citra.citra_emu.utils

import android.content.Context
import android.content.DialogInterface
import android.text.format.Formatter
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import java.lang.ref.WeakReference
import org.citra.citra_emu.NativeLibrary
import org.citra.citra_emu.R

/**
 * What is shown instead of loading a save state whose format is older than what this version loads
 */
object ObsoleteSavestates {
    private var shown = WeakReference<AlertDialog>(null)

    /**
     * Says that the save state can not be loaded, and offers to delete all such ones out of
     * [savestates], the save states of one game. Keeping them is what happens unless the user
     * chooses otherwise: there may be progress in them that an older version can still recover.
     *
     * @param delete deletes them, and returns how many
     */
    fun show(
        context: Context,
        savestates: Array<out NativeLibrary.SaveStateInfo>,
        delete: () -> Int
    ) {
        // (A hotkey that is held down asks again and again)
        if (shown.get()?.isShowing == true) {
            return
        }
        val obsolete = savestates.filter { it.obsolete }
        if (obsolete.isEmpty()) {
            return
        }
        val resources = context.resources
        val size = Formatter.formatShortFileSize(context, obsolete.sumOf { it.fileSize })
        val message = context.getString(R.string.savestate_obsolete_message) + "\n\n" +
            resources.getQuantityString(
                R.plurals.savestate_obsolete_count,
                obsolete.size,
                obsolete.size,
                size
            )
        val dialog = MaterialAlertDialogBuilder(context)
            .setTitle(R.string.savestate_obsolete_title)
            .setMessage(message)
            .setPositiveButton(R.string.savestate_obsolete_keep, null)
            .setNegativeButton(
                resources.getQuantityString(
                    R.plurals.savestate_obsolete_delete,
                    obsolete.size,
                    obsolete.size
                )
            ) { _, _ ->
                val deleted = delete()
                val result = if (deleted > 0) {
                    resources.getQuantityString(
                        R.plurals.savestate_obsolete_deleted,
                        deleted,
                        deleted
                    )
                } else {
                    context.getString(R.string.savestate_obsolete_not_deleted)
                }
                Toast.makeText(context, result, Toast.LENGTH_SHORT).show()
            }
            .show()
        // Where a controller's button press goes
        dialog.getButton(DialogInterface.BUTTON_POSITIVE)?.requestFocus()
        shown = WeakReference(dialog)
    }
}
