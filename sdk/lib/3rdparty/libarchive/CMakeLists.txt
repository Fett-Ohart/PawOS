
list(APPEND SOURCE
    archive_acl.c
    archive_blake2s_ref.c
    archive_blake2sp_ref.c
    archive_check_magic.c
    archive_crc32.c
    archive_cryptor.c
    archive_digest.c
    archive_entry.c
    archive_entry_copy_stat.c
    archive_entry_link_resolver.c
    archive_entry_sparse.c
    archive_entry_stat.c
    archive_entry_strmode.c
    archive_entry_xattr.c
    archive_hmac.c
    archive_options.c
    archive_pack_dev.c
    archive_ppmd7.c
    archive_ppmd8.c
    archive_random.c
    archive_rb.c
    archive_read.c
    archive_read_add_passphrase.c
    archive_read_append_filter.c
    archive_read_open_memory.c
    archive_read_set_format.c
    archive_read_set_options.c
    archive_read_support_filter_bzip2.c
    archive_read_support_filter_compress.c
    archive_read_support_filter_gzip.c
    archive_read_support_filter_none.c
    archive_read_support_filter_xz.c
    archive_read_support_filter_zstd.c
    archive_read_support_format_7zip.c
    archive_read_support_format_rar.c
    archive_read_support_format_rar5.c
    archive_read_support_format_raw.c
    archive_read_support_format_tar.c
    archive_read_support_format_zip.c
    archive_string.c
    archive_string_sprintf.c
    archive_time.c
    archive_util.c
    archive_virtual.c
    archive_windows.c
    pawos_compat.c)

add_library(libarchive STATIC ${SOURCE})
target_compile_definitions(libarchive
    PRIVATE HAVE_CONFIG_H
    PUBLIC LIBARCHIVE_STATIC)
# The CreateFile2 paths (Windows 8 and later) need parts of the headers we don't have
target_compile_options(libarchive PRIVATE
    -U_WIN32_WINNT -D_WIN32_WINNT=0x0601 -UWINVER -DWINVER=0x0601 -UNTDDI_VERSION -DNTDDI_VERSION=0x06010000)
target_include_directories(libarchive
    PRIVATE . ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/mbedtls
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(libarchive bzip2 liblzma zlib zstd)
add_dependencies(libarchive psdk)
