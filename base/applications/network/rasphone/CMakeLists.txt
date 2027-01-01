
add_executable(rasphone rasphone.c rasphone.rc)
set_module_type(rasphone win32gui UNICODE)
add_importlibs(rasphone rasdlg shell32 user32 msvcrt kernel32)
add_cd_file(TARGET rasphone DESTINATION reactos/system32 FOR all)
