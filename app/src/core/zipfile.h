#pragma once
// Reading ZIP files (stored and deflated members, no encryption, no ZIP64): a Tick session is often sent as one.
#include <QByteArray>
#include <QString>

namespace lt {

// Raw deflate data (RFC 1951) of known length unpacked; false when damaged or not exactly that long.
bool inflateRaw(const QByteArray& in, qsizetype size, QByteArray* out);

// Unpacks a ZIP into a new folder. Names that lead outside the folder are refused, every member's CRC is checked.
bool unzip(const QString& zip, const QString& folder, QString* error);

// The recording or session inside a ZIP: unpacked once into the recordings folder (LibreTap's own, `workspace`), and
// found there again when the same ZIP is opened later. Empty (and *error) when it holds none, or several.
QString openZip(const QString& zip, const QString& workspace, QString* error);

}  // namespace lt
