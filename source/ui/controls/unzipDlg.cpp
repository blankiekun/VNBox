/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "boxedwine.h"
#include "../boxedwineui.h"
#include "../../io/fszip.h"
#include "../../util/threadutils.h"
#include "knativethread.h"

UnzipDlg::UnzipDlg(Msg title, BString label, BString zipFilePath, BString destDirPath, std::function<void(bool)> onCompleted) : BaseDlg(title, 400, 170), label(label), onCompleted(onCompleted) {
    // The thread only records progress and the result; finish() reports it on
    // the UI thread.
    runInBackgroundThread([this, zipFilePath, destDirPath]() {
        this->errorMsg = FsZip::unzip(zipFilePath, destDirPath, [this](U32 percentDone, BString currentFile) {
            this->percentDone = percentDone;
            std::lock_guard<std::mutex> lock(this->currentFileMutex);
            this->currentFile = currentFile;
            });
        this->unzipDone = true;
        });
    GlobalSettings::useFastFrameRate(true);
}

UnzipDlg::~UnzipDlg() {
    // The unzip thread writes into this dialog until it ends.
    while (!this->unzipDone) {
        KNativeThread::sleep(1);
    }
    GlobalSettings::useFastFrameRate(false);
}

void UnzipDlg::finish() {
    // Called from run(), inside this dialog's popup: close it first and run
    // onCompleted next frame, outside the popup, since it may open new dialogs.
    BString error = this->errorMsg;
    std::function<void(bool)> onCompleted = this->onCompleted;
    this->done();
    runOnMainUI([error, onCompleted]() {
        if (error.length()) {
            new OkDlg(Msg::GENERIC_DLG_ERROR_TITLE, error, nullptr, 500, 300);
        }
        onCompleted(error.length() == 0);
        return false;
        });
}

void UnzipDlg::run() {
    if (this->unzipDone) {
        finish();
        return;
    }
    ImGui::Dummy(ImVec2(0.0f, this->extraVerticalSpacing));
    ImGui::SetCursorPosX(this->width / 2 - ImGui::GetSpinnerWidth() / 2);
    ImGui::Spinner("1");
    ImGui::Dummy(ImVec2(0.0f, this->extraVerticalSpacing));
    ImGui::SetCursorPosX(this->width / 2 - ImGui::CalcTextSize(this->label.c_str()).x / 2);
    SAFE_IMGUI_TEXT(this->label.c_str());
    
    ImGui::Dummy(ImVec2(0.0f, this->extraVerticalSpacing));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::SameLine(this->extraVerticalSpacing * 2);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImGui::GetColorU32(ImGuiCol_ButtonActive));
    ImGui::ProgressBar(this->percentDone / 100.0f, ImVec2(this->width - this->extraVerticalSpacing * 4, 0));
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0.0f, this->extraVerticalSpacing));
    BString l;
    {
        std::lock_guard<std::mutex> lock(this->currentFileMutex);
        l = "Unzipping " + this->currentFile;
    }
    ImGui::SetCursorPosX(this->width / 2 - ImGui::CalcTextSize(l.c_str()).x / 2);
    SAFE_IMGUI_TEXT(l.c_str());
}