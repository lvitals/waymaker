# wmpolkit

The authentication agent of Waymaker's session, on libwings: when a program
needs an administrator's permission (`pkexec`, a new account in WPrefs, a
disk, a printer), polkit asks this program to have someone authenticate.

- registered on the system bus for the session it runs in (logind);
- a panel: what is asked, who authenticates (one of the people polkit
  accepts: you, else an administrator), the password; a wrong one is said
  and asked again; the accessibility and the zoom of libwings (the screen
  keyboard is the session's own);
- two programs asking at once: the second waits its turn, the first is
  never cancelled for it;
- the password is never checked here: polkit's own helper does it (PAM, as
  root) through `/run/polkit/agent-helper.socket`, or the setuid
  `polkit-agent-helper-1` of older polkits; the agent passes the
  conversation between the panel and the helper.

```
make
sudo make install PREFIX=/usr
```

Waymaker starts it with the session (found in `PATH`; not when nested,
where the desktop outside has its own agent). Other sessions:
`/etc/xdg/autostart/wmpolkit.desktop`, or the systemd user unit
`wmpolkit.service` (`systemctl --user enable wmpolkit`); a second agent
for the same session is refused by polkit and ends. Nothing of polkit is
linked.
