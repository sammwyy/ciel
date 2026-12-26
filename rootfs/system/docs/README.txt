Welcome to Ciel!

The standard ISO keeps changes in RAM for this session only.
With a selected Ciel data image, your home, configuration and data
survive reboot. Use sync and shut down cleanly. /tmp and /run reset.

Try this in the console or Terminal:
  ls /
  cd ~
  echo 'hello world' > greeting.txt
  cat greeting.txt | grep hello | head -n 1
  grep world < greeting.txt && echo found
  corebox ls -la
  help

In a graphical session:
  which edit
  open greeting.txt

The desktop lists graphical bundles in /apps and ~/.apps.
After installing or changing a personal bundle, run refresh.
Use Ctrl+Enter in Files to inspect a bundle instead of launching it.
