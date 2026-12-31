#include "StarExportWriter.hpp"
#include "StarFile.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(Sb2ExportWriterTest, SanitizeName) {
  EXPECT_EQ(ExportWriter::sanitizeName("chronicle_ab12_day7").value("<none>"), String("chronicle_ab12_day7"));
  EXPECT_EQ(ExportWriter::sanitizeName("Chronicle-ABC").value("<none>"), String("chronicle-abc"));
  // Path separators, dots and drive letters can never leave the export directory.
  EXPECT_EQ(ExportWriter::sanitizeName("../../etc/passwd").value("<none>"), String("______etc_passwd"));
  EXPECT_EQ(ExportWriter::sanitizeName("C:\\Windows\\x.dll").value("<none>"), String("c__windows_x_dll"));
  EXPECT_EQ(ExportWriter::sanitizeName("a b.txt").value("<none>"), String("a_b_txt"));
  // Non ASCII bytes are replaced byte by byte.
  EXPECT_EQ(ExportWriter::sanitizeName("den\xc3\xadk").value("<none>"), String("den__k"));
  // Nothing usable left.
  EXPECT_FALSE(ExportWriter::sanitizeName("").isValid());
  EXPECT_FALSE(ExportWriter::sanitizeName("...").isValid());
  EXPECT_FALSE(ExportWriter::sanitizeName("__--").isValid());
  EXPECT_FALSE(ExportWriter::sanitizeName("\xc3\xad").isValid());
  // Long names are cut.
  auto longName = ExportWriter::sanitizeName(String('a', 200));
  ASSERT_TRUE(longName.isValid());
  EXPECT_EQ(longName->size(), ExportWriter::MaxNameLength);
}

TEST(Sb2ExportWriterTest, WriteAndReplace) {
  auto dir = File::temporaryDirectory();
  String exportDir = File::relativeTo(dir, ExportWriter::DirectoryName);
  {
    String path = ExportWriter::write(exportDir, "Chronicle/1", "day 1 | market | hello\n");
    EXPECT_EQ(path, File::relativeTo(exportDir, "chronicle_1.txt"));
    EXPECT_TRUE(File::isFile(path));
    EXPECT_EQ(File::readFileString(path), String("day 1 | market | hello\n"));

    // Same name replaces the earlier export.
    String again = ExportWriter::write(exportDir, "chronicle_1", "second");
    EXPECT_EQ(again, path);
    EXPECT_EQ(File::readFileString(path), String("second"));

    // Only the export itself is in the directory (no leftover temporary file).
    EXPECT_EQ(File::dirList(exportDir).size(), 1u);
  }
  File::removeDirectoryRecursive(dir);
}

TEST(Sb2ExportWriterTest, RefusesBadNameAndOversizedText) {
  auto dir = File::temporaryDirectory();
  String exportDir = File::relativeTo(dir, ExportWriter::DirectoryName);
  {
    EXPECT_THROW(ExportWriter::write(exportDir, "../..", "x"), ExportWriterException);
    EXPECT_THROW(ExportWriter::write(exportDir, "big", String('x', 101), 100), ExportWriterException);
    // Exactly at the limit is fine.
    EXPECT_NO_THROW(ExportWriter::write(exportDir, "edge", String('x', 100), 100));
    // A refused export leaves nothing behind.
    EXPECT_FALSE(File::exists(File::relativeTo(exportDir, "big.txt")));
    EXPECT_EQ(File::dirList(exportDir).size(), 1u);
    // The default limit is 2 MiB.
    EXPECT_EQ(ExportWriter::MaxExportBytes, 2u * 1024u * 1024u);
    EXPECT_THROW(ExportWriter::write(exportDir, "huge", String('x', ExportWriter::MaxExportBytes + 1)), ExportWriterException);
  }
  File::removeDirectoryRecursive(dir);
}
