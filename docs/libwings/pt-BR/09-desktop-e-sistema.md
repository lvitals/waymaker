# 9. Integração com o desktop e serviços do sistema

A libwings lê os arquivos do freedesktop.org por conta própria e pergunta aos
programas do próprio sistema (`pactl`, `nmcli`, `bluetoothctl`, `passwd`...)
ou aos seus serviços D-Bus, em vez de ligar bibliotecas. Nada aqui precisa de
mais que a biblioteca C.

## Aplicativos — `WDesktop.h`

### Entradas .desktop

```c
WMDesktopEntry *e = WMFindApplication("wterm");          /* by ID, app_id or StartupWMClass */
if (e) {
	printf("%s: %s\n", WMDesktopEntryName(e), WMDesktopEntryComment(e));
	WMLaunchDesktopEntry(e, NULL, 0);                    /* detached, in its own session */
}
```

| Função | Para quê |
|---|---|
| `WMReadDesktopEntry(caminho, id)`, `WMFreeDesktopEntry` | um arquivo |
| `WMDesktopEntryName`, `...GenericName`, `...Comment` (traduzidos), `...Icon`, `...Exec`, `...Type`, `...ID`, `...Path`, `...StartupWMClass`, `...Terminal`, `...Categories`, `...Keywords`, `...KeyFile` | as chaves dele |
| `WMDesktopEntryShouldShow` | se deve ser listado (não oculto, para este desktop, TryExec encontrado) |
| `WMDesktopEntryCommand(e, arquivos, n)` | o argv com os códigos de campo expandidos (libere com `WMFreeStringList`) |
| `WMLaunchDesktopEntry(e, arquivos, n)` | iniciado, desvinculado; no terminal quando `Terminal=true` |
| `WMLaunchCommand(argv, pasta, terminal)`, `WMLaunchTerminal(pasta)` | qualquer comando, o terminal |
| `WMSetLaunchTokenProvider`, `WMSetLauncherOverrides` | tokens de ativação, programas que substituem outros |
| `WMGetApplications()`, `WMRescanApplications()`, `WMFindApplication(id)` | os instalados |
| `WMGetApplicationCategories()` | por categoria, como os menus mostram (`WMAppCategory`) |
| `WMReadKeyFile`, `WMKeyFileString`, `WMKeyFileLocaleString`, `WMKeyFileBool`, `WMKeyFileInt`, `WMKeyFileList`, `WMKeyFileGroups`, `WMFreeKeyFile` | qualquer arquivo no formato `.desktop` |

### Tipos de arquivo e seus programas

```c
char *type = WMMimeTypeOfFile(path);                       /* "image/png", new */
WMDesktopEntry *app = WMDefaultApplicationForMimeType(type);
WMArray *all = WMApplicationsForMimeType(type);            /* the default first */
const char *what = WMMimeTypeComment(type);                /* "PNG image" in the session's language */
WMArray *icons = WMMimeTypeIconNames(type);                /* names to look for in the theme */
```

Também `WMMimeTypeOfName` (só pelo nome), `WMMimeParentTypes`,
`WMMimeTypeIsA(tipo, "text/plain")`, `WMMimeCanonicalType`,
`WMSetDefaultApplicationForMimeType(tipo, id)` (grava o `mimeapps.list`),
`WMForgetMimeData`. Para abrir arquivos como um gerenciador de arquivos faz,
use `WMOpenFiles` ([capítulo 5](05-menus-e-paineis.md)).

### Os arquivos do menu de aplicativos

`WMReadApplicationsMenu(paraEdição)` lê o menu da Desktop Menu Specification
numa árvore de `WMAppMenuNode`; `WMFreeApplicationsMenu`,
`WMApplicationsMenuStamp` (muda quando os arquivos mudam). Edição como os
editores de menu fazem: `WMAppMenuSetVisible`, `WMAppMenuEditEntry`,
`WMAppMenuEditMenu`, `WMAppMenuNewEntry`, `WMAppMenuNewMenu`,
`WMAppMenuNewSeparator`, `WMAppMenuDelete`, `WMAppMenuMove`,
`WMAppMenuCanRevert`, `WMAppMenuRevert`, `WMAppMenuRestoreSystem`.

### Temas de ícones

`WMFindIconFile(nome, tamanho, escala)` (com as alternativas `a-b-c` → `a-b`
→ `a`), `WMFindExactIconFile`, `WMGetIconThemeName`, `WMSetIconThemeName`,
`WMListIconContexts`, `WMListIconNames(contexto)`. Para desenhar um ícone,
use `WMCreatePixmapFromIconName` ([capítulo 6](06-desenho.md)).

### Outros dados do desktop

| Função | Para quê |
|---|---|
| `WMUserDirectory("DOWNLOAD", "Downloads")` | as pastas com nome do usuário (*nova*) |
| `WMCurrentDesktops()` | `$XDG_CURRENT_DESKTOP` como lista |
| `WMReadDesktopSessions`, `WMFindDesktopSession`, `WMFreeDesktopSessions`, `WMDesktopExecWithoutFieldCodes` | as sessões em que se pode entrar |
| `WMGetDesktopColors(toolkit, &cores)`, `WMDesktopToolkit()` | as cores do tema GTK ou Qt |

## D-Bus

A libwings fala D-Bus sozinha. Uma **chamada** (sem esperar) e a resposta:

```c
WMDBus *bus = WMDBusOpenSession();                    /* or WMDBusOpenSystem() */
WMPropList *args = WMCreatePLArray(NULL);
/* add the arguments as strings, arrays, dictionaries (see below) */
unsigned serial = WMDBusCall(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                             "org.freedesktop.Notifications", "Notify", "susssasa{sv}i", args);
WMReleasePropList(args);
```

Argumentos e respostas são property lists: strings para strings e números
(`"YES"`/`"NO"` para booleanos), dados para `ay`, arrays para arrays e
estruturas, dicionários para `a{..}`; `WMDBusVariant(assinatura, valor)` cria
uma variante.

Um **serviço**: ponha `WMDBusFD(bus)` num handler de entrada e leia as
mensagens:

```c
static void busReadable(int fd, int mask, void *data)
{
	WMDBus *bus = data;
	do {
		WMDBusMessage *m = WMDBusRead(bus);
		if (m == NULL)
			return;                                   /* the bus is gone */
		if (WMDBusMessageIsCall(m) && strcmp(WMDBusMessageMember(m), "Ping") == 0)
			WMDBusReply(bus, m, "s", reply);
		WMDBusFreeMessage(m);
	} while (WMDBusQueued(bus) > 0);
}

if (WMDBusRequestName(bus, "org.example.MyApp"))
	WMAddInputHandler(WMDBusFD(bus), WIReadMask, busReadable, bus);
```

| Função | Para quê |
|---|---|
| `WMDBusOpenSession`, `WMDBusOpenSystem`, `WMDBusClose`, `WMDBusFD`, `WMDBusQueued` | a conexão |
| `WMDBusRequestName` | ser dono de um nome |
| `WMDBusRead`, `WMDBusFreeMessage` | mensagens (chamadas, respostas, sinais) |
| `WMDBusMessageIsCall`, `WMDBusMessageIsSignal`, `WMDBusMessageIsError`, `WMDBusMessageErrorName`, `WMDBusMessagePath`, `WMDBusMessageInterface`, `WMDBusMessageMember`, `WMDBusMessageSender`, `WMDBusMessageSignature`, `WMDBusMessageReplySerial`, `WMDBusMessageArguments` (array *novo*), `WMDBusMessageAllowsInteraction` | ler uma mensagem |
| `WMDBusReply`, `WMDBusReplyError` | responder uma chamada |
| `WMDBusCall`, `WMDBusCallInteractive` | chamar (interativa: o polkit pode pedir senha) |
| `WMDBusSignal` | um sinal do serviço |
| `WMEmitSessionSignal(caminho, interface, membro, ints, n)` | um sinal rápido para a sessão |

## Energia e a sessão

| Função | Para quê |
|---|---|
| `WMPowerActionAvailable(WMPowerOff / WMPowerReboot / WMPowerSuspend / WMPowerHibernate)`, `WMPowerActionCommand` | o que o sistema pode fazer e como |
| `WMReadPowerProfiles(&oferecidos, &ativo)`, `WMSetPowerProfile`, `WMPowerProfileName` | perfis de energia (desempenho, equilibrado, economia) |
| `WMInhibitLogind(o quê, quem, por quê, modo)` | uma trava do logind (o botão de ligar, a tampa, a suspensão): um descritor, fechado para soltar |

## Contas — `WAccounts.h`

| Função | Para quê |
|---|---|
| `WMReadUserAccounts(NULL, 0)`, `WMFreeUserAccounts` | as contas das pessoas (`WMUserAccount`: name, realName, home, shell, uid) |
| `WMGetUserAccount`, `WMFreeUserAccount`, `WMIsLoginShell`, `WMMinimumPeopleUid` | uma conta |
| `WMUserAccountPicture`, `WMCreateUserAccountPixmap(scr, conta, tamanho)` | a foto dela (ou as iniciais sobre uma cor) |
| `WMLoadUserPicture`, `WMCreateUserPicturePixmap`, `WMSetUserAccountPicture`, `WMSetUserPictureFolder` | fotos de pessoas |
| `WMUserAccountServiceValue(nome, "Language")` | as chaves do AccountsService |
| `WMAccountsServiceAvailable`, `WMSetAccountRealName`, `WMSetAccountServicePicture`, `WMSetAccountPassword`, `WMCreateAccount`, `WMDeleteAccount`, `WMIsValidAccountName` | mudanças pelo serviço de contas (o polkit pergunta) |
| `WMChangeOwnPassword(atual, nova, erro, tam)` | pelo `passwd` |

## Executando programas do sistema — `WCmdRun.h`, `WCmdJob.h`

```c
const char *args[] = { "-t", "-f", "DEVICE,STATE", "device", NULL };
int status;
char *out = cmd_run("nmcli", args, 0, &status);    /* no shell; English messages; new */
```

| Função | Para quê |
|---|---|
| `cmd_run(programa, args, comErro, &status)` | executa e devolve a saída (bloqueia: só comandos curtos) |
| `cmd_run_input(programa, args, entrada, comErro, &status)` | o mesmo, com `entrada` na entrada padrão: uma senha nunca vai nos argumentos, que qualquer usuário pode ler |
| `cmd_have(programa)` | encontrado no `PATH` |
| `cmd_launch(programa, arg)` | iniciado por conta própria, sem esperar |
| `cmd_strip_escapes(texto)` | sequências de escape de terminal removidas |
| `cmdjob_start(programa, args, fim, data)`, `cmdjob_busy`, `cmdjob_stop` | em segundo plano: `fim(status, saída, data)` no final, e a janela continua respondendo |

Nunca ponha um texto digitado pela pessoa num comando de shell: passe-o como
argumento (`cmd_run`, `WMLaunchCommand`) — sem aspas para errar.

## Som — `WAudio.h`

```c
AudioState s;
if (audio_read(&s, 1)) {                                  /* 1: the programs too */
	const AudioDevice *out = audio_default(&s, AUDIO_OUTPUT);
	audio_set_volume(AUDIO_OUTPUT, out->name, 60);
}
```

Saídas e entradas (`AudioDevice`: volume, balanço, mudo, padrão), os
programas tocando e gravando (`AudioStream`), as placas e seus perfis
(`AudioCard`): `audio_read`, `audio_read_cards`, `audio_default`,
`audio_card_of`, `audio_set_volume`, `audio_set_mute`, `audio_toggle_mute`,
`audio_set_default`, `audio_set_stream_volume`, `audio_toggle_stream_mute`,
`audio_move_stream`, `audio_set_profile`, `audio_set_volume_balance`,
`audio_channel_volumes`; mudanças conforme acontecem: `audio_subscribe` (um
descritor para observar), `audio_subscribe_stop`; o nível de uma entrada:
`audio_meter_start`, `audio_meter_level`, `audio_meter_stop`; o que
uma saída toca, para desenhar: `audio_wave_start`.

## Rede — `WNetConf.h`, `WNetPanel.h`

`netconf_read(&estado)` lê o rádio Wi-Fi, os dispositivos, as redes ao
alcance e as conexões salvas (`NetState`); `netconf_read_details`,
`netconf_device_of_type`, `netconf_state_text`, `netconf_is_enterprise`,
`netconf_run`. `netconf_read_profile` e `netconf_profile_args` leem e mudam
uma conexão salva (conectar sozinha, endereço IPv4 fixo, DNS);
`netconf_set_wifi_password`, a senha dela. As **Configurações de Rede** como janela ou dentro de uma
página de outro programa:

```c
netpanel_show(scr, NETPANEL_WIFI, 0);         /* a window */
netpanel_embed(scr, ownerWindow, frame);      /* inside a frame */
netpanel_layout();                            /* after the frame changed size */
netpanel_active(1);                           /* the page is shown: keep it up to date */
netpanel_release();                           /* before the frame goes */
```

`netpanel_has(aba)` diz se este computador tem Wi-Fi, Ethernet ou VPN (mostre
só o que o hardware tem); `netpanel_select(aba)` mostra uma página.

## Bluetooth — `WBtConf.h`, `WBtPanel.h`

`bt_read(&estado)`, `bt_read_summary` (`BtState`: o adaptador, os
dispositivos com tipo e bateria), `bt_kind`, `bt_valid_addr`. As
**Configurações de Bluetooth**: `btpanel_show`, `btpanel_embed`,
`btpanel_layout`, `btpanel_active`, `btpanel_release`, `btpanel_searching`.

## Baterias e luzes — `WPowerSupply.h`, `WBacklight.h`

```c
PowerSupply *ps = power_supply_create(POWER_SUPPLY_DIR);
power_supply_read(ps);
for (size_t i = 0; i < ps->nbatteries; i++)
	printf("%s %llu%%\n", ps->batteries[i].name, (unsigned long long)ps->batteries[i].capacity);
power_supply_destroy(ps);
```

`power_supply_status` (na tomada ou não), `power_supply_minutes_left` (até
acabar, só enquanto descarrega), `battery_status_parse`; sem `/sys`
(os BSDs), `power_supply_create_apm`.

`WMLightGet(WMLightScreen)`, `WMLightSet(WMLightKeyboard, 50)`,
`WMLightSteps`, `WMLightFind`: o brilho da tela e a luz do teclado.

O que este computador tem (para oferecer só o que funciona): `WMHasBattery`,
`WMHasBluetooth`, `WMHasLid`, `WMHasSoundServerClient`,
`WMHasNetworkManagerClient`, `WMHasPowerProfiles`, `WMProgramInstalled`,
`WMProgramRunning` (`WDockApps.h`).

## Captura de tela

`WCapture.h` captura os monitores e as janelas (wlr-screencopy,
ext-image-copy-capture):

```c
const char *error;
if (shot_connect(&error)) {
	double scale;
	RImage *all = shot_capture(shot_layout_box(), 0, &scale, &error);
	RSaveImage(all, "screen.png", "PNG");
	RReleaseImage(all);
	shot_disconnect();
}
```

Também `shot_output_count`, `shot_output`, `shot_find_output`,
`shot_can_capture_windows`, `shot_capture_window`, gravações
(`shot_record_box`, `shot_record_window`) e streams para o laço `poll`
próprio de um programa (`shot_stream_monitor`, `shot_stream_window`,
`shot_stream_fd`, `shot_stream_dispatch`, `shot_stream_image`,
`shot_stream_next`, cópia zero com `shot_stream_wrap`/`shot_stream_into`),
`shot_parse_geometry`.

`WWaymaker.h` faz perguntas ao compositor Waymaker: `wm_ask_select_area`,
`wm_ask_select_window`, `wm_ask_active_window`, `wm_ask_windows`,
`wm_ask_pointer_output`, `wm_ask_countdown`, `wm_ask_begin_capture`,
`wm_ask_end_capture`, `wm_ask_keep_clipboard`, `wm_ask_keep_on_top`,
`wm_ask_close` (respostas `WM_ASK_DONE`, `WM_ASK_CANCELLED`,
`WM_ASK_FAILED`).

`WScreenMap.h` desenha os monitores como estão posicionados, com as janelas
(`WMCreateScreenMap`, `WMAddScreenMapMonitor`, `WMAddScreenMapWindow`,
`WMSetScreenMapChoice`, `WMSetScreenMapAction`...), e roda o painel que
pergunta qual monitor ou janela compartilhar: `WMRunSourceChooser`.

## Teclado na tela

`WVirtualKeyboard.h` dá as teclas, o layout delas (`"us"`, `"br"`) e o que
um toque envia; um compositor o desenha com `WMPaintVirtualKeyboard`. Um
programa que o mostra ele mesmo (um quiosque, uma tela de login) usa o
widget:

```c
WMKeyboardView *kv = WMCreateKeyboardView(content, "br");
WMSetKeyboardViewTarget(kv, win);          /* types into the focused view of win */
WMAddBoxWidget(content, kv, False, True);
```

Também `WMSetKeyboardViewLayout`, `WMSetKeyboardViewHideAction`,
`WMResetKeyboardView`, `WMKeyboardViewSend`, e o modelo do teclado
(`WMCreateVirtualKeyboard`, `WMVirtualKeyboardKeyAt`,
`WMVirtualKeyboardPress`, `WMVirtualKeyboardRelease`...).
