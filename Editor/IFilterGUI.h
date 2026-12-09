/*
    This file is part of EqualizerAPO, a system-wide equalizer.
    Copyright (C) 2015  Jonas Thedering

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with this program; if not, write to the Free Software Foundation, Inc.,
    51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <QWidget>
#include <QVariantMap>

class IFilterGUI : public QWidget
{
	Q_OBJECT

public:
    virtual void setModuleBypassed(bool bypassed) {setEnabled(!bypassed);}
	IFilterGUI(QWidget* parent = 0);
	virtual ~IFilterGUI();

	virtual void configureChannels(std::vector<std::wstring>& channelNames) {}

	virtual void store(QString& command, QString& parameters) = 0;

	virtual void loadPreferences(const QVariantMap& prefs) {}
	virtual void storePreferences(QVariantMap& prefs) {}
	virtual void prepareDelete() {}
	// Called before a wrapper serializes a structural change such as module
	// bypass. Stateful children can commit their live state without closing.
	virtual bool checkpointPendingEdits() { return true; }
    virtual bool flushPendingEdits() { return true; }
    // Collects state that is live in an external process but not yet in the
    // row text (for example an open VST panel). Returns true when store()
    // must be called again before the row widget is destroyed or saved.
    virtual bool commitPendingState() { return false; }
    // State that is live but not yet in the row text, for the analysis
    // (an open VST panel). Returns false when the row text is current.
    virtual bool getLiveState(std::wstring& hostId, std::wstring& chunkData, std::unordered_map<std::wstring, float>& paramMap) const { return false; }

signals:
	void updateModel();
	void updateChannels();
	// The live state changed without a row text change; rerun the analysis.
	void liveStateChanged();
};
