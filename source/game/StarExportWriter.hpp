#pragma once

#include "StarString.hpp"
#include "StarMaybe.hpp"
#include "StarException.hpp"

namespace Star {

STAR_EXCEPTION(ExportWriterException, StarException);

// Writes plain text exports for server side scripts (sb2 F9, chronicle export)
// into a single dedicated directory. Scripts never choose a path: the name is
// reduced to [a-z0-9_-], the file always gets the ".txt" extension and lands
// directly in the export directory, so there is no way to escape it or to
// overwrite anything but an earlier export with the same name.
namespace ExportWriter {
  // Directory under the storage directory that holds every export.
  extern char const* const DirectoryName;
  // Hard upper bound of one export (bytes of UTF-8 text).
  size_t const MaxExportBytes = 2 * 1024 * 1024;
  // Longest sanitized name (without the extension).
  size_t const MaxNameLength = 64;

  // Lowercases ASCII letters, keeps [a-z0-9_-], replaces any other character
  // (including every non ASCII byte) with '_' and cuts the result to
  // MaxNameLength characters. Returns nothing if the result would be empty or
  // made only of '_' and '-' characters.
  Maybe<String> sanitizeName(String const& name);

  // Writes text to <directory>/<sanitized name>.txt, creating the directory if
  // needed, replacing an earlier export of the same name through a temporary
  // file and a rename. Returns the full path of the written file. Throws
  // ExportWriterException for an invalid name, text above maxBytes or an I/O
  // failure; nothing is written in that case.
  String write(String const& directory, String const& name, String const& text, size_t maxBytes = MaxExportBytes);
}

}
