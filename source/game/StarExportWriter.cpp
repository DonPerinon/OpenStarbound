#include "StarExportWriter.hpp"
#include "StarFile.hpp"

namespace Star {

char const* const ExportWriter::DirectoryName = "sb2_exports";

Maybe<String> ExportWriter::sanitizeName(String const& name) {
  std::string out;
  bool meaningful = false;
  for (char c : name.utf8()) {
    if (out.size() >= MaxNameLength)
      break;
    if (c >= 'A' && c <= 'Z')
      c = c - 'A' + 'a';
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      meaningful = true;
      out.push_back(c);
    } else if (c == '_' || c == '-') {
      out.push_back(c);
    } else {
      out.push_back('_');
    }
  }
  if (!meaningful)
    return {};
  return String(out);
}

String ExportWriter::write(String const& directory, String const& name, String const& text, size_t maxBytes) {
  auto safeName = sanitizeName(name);
  if (!safeName)
    throw ExportWriterException(strf("export name '{}' has no usable characters (allowed: a-z 0-9 _ -)", name));
  if (text.utf8Size() > maxBytes)
    throw ExportWriterException(strf("export '{}' is {} bytes, the limit is {} bytes", *safeName, text.utf8Size(), maxBytes));

  String path = File::relativeTo(directory, *safeName + ".txt");
  try {
    if (!File::isDirectory(directory))
      File::makeDirectoryRecursive(directory);
    File::overwriteFileWithRename(text, path);
  } catch (std::exception const& e) {
    throw ExportWriterException(strf("cannot write export '{}': {}", path, outputException(e, false)));
  }
  return path;
}

}
