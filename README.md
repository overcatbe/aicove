<p align="center"><img src="assets/logo.svg" alt="AIcove" width="160"></p>

# AIcove

**[aicove.dev](https://aicove.dev)** · **[What's new](CHANGES.md)**

A desktop program for talking, writing and working with personas that run on your own models
([llama.cpp](https://github.com/ggml-org/llama.cpp)), on Linux. One user, one machine, no
browser and no server of its own: AIcove talks to llama-server on this machine.

Written in C on X11. One small program, nothing else to install. It looks like your desktop:
the colours and font of your GTK theme (XFCE, MATE, Cinnamon, GNOME …), of KDE Plasma, or of
slynx.

<p align="center"><img src="assets/screenshot.png" alt="AIcove: a chat with Buddy, a picture of a sunset on Mars" width="700"></p>

> ### New: AIcove 1.0 is written in C
>
> AIcove is a new program now: one small native program in C instead of Python and Qt. It starts
> at once, needs nothing else installed and looks like your desktop. The Python version (0.3 and
> older) is no longer supported.
>
> **Coming from the Python version:** back up your `~/AIcove` folder first
> (`cp -a ~/AIcove ~/AIcove-old`), remove the old program, then install the C version from the
> [Releases page](https://github.com/overcatbe/aicove/releases). Your personas and stories carry
> over; [Coming from the Python version](#coming-from-the-python-version) says how, step by step.
>
> **New in it:**
>
> - **1.41**: **fully on par with the Python version again.** Stop all is back; the chat's model and
>   the picture server take turns on one and the same machine (the one that needs the graphics
>   card stops the other and starts it again afterwards); and AIcove **listens**: hold the
>   microphone beside Send and talk instead of typing ([Setting up Listen](#setting-up-listen)).
>   Also new: personas can look at your machines (commands only if you allow them, each after your
>   yes), no limit on tool rounds, and Scotty, a new starter persona
> - **1.4**: windows fit the screen and open at the size you left them; a model is no longer
>   stopped halfway through a long answer
> - **1.0.1**: a menu bar at the top (Personas, Writing, Jobs, Settings), the persona's buttons with
>   their names, Never write in Settings
> - **Your other machines**: use the models, image servers, voices and search of another computer
>   (a GPU box) through an **ssh tunnel**, encrypted; AIcove opens no port of its own. With AIcove or
>   slynx there, AIcove starts and stops them; servers that already run there by themselves
>   (llama-server, LM Studio, Ollama, Forge, SearXNG …) are found and used as they are
> - **Add a machine…**: a wizard that connects a new computer: its key checked, AIcove's key put
>   there with its password (asked once, never kept), and it's in your `~/.ssh/config`
> - In the chat, **Pictures and Voice** come from this machine or another one, as you pick
> - **Packages** for Slackware, Debian / Ubuntu and Arch, a SlackBuild and a man page
> - It **looks like your desktop**: the colours and font of your GTK or KDE theme (or slynx's),
>   and it follows when you change them
> - **llama-server and your models are found by themselves**
> - **Knowledge** in a window of its own: each persona's files, Add…, into the trash
> - Its own **file chooser**, so it needs no file manager
> - **Jobs** belong to a persona now and replace the agents

The Python version's code stays in the [`python-final`](https://github.com/overcatbe/aicove/tree/python-final)
branch.

## Why AIcove exists

We liked Open WebUI. It did what we needed, until it started growing into something we didn't need.

User management, teams, permissions, collaboration features, additional services and an
increasingly large dependency stack. All useful to somebody, no doubt. But not to someone sitting
at their own Linux machine, wanting a private conversation with a locally running AI.

Our Open WebUI install took almost 3.6 GB of disk space before a single model was downloaded,
and it felt considerably slower. That's an extraordinary amount of infrastructure for what we
actually wanted: a window to talk to our personas.

So we built AIcove.

**Linux first, not as an afterthought.** AIcove is a native X11 program in C, developed on
Slackware. No browser frontend, no Electron, no Python, no separate web application server.

**One person, one private environment.** AIcove has no user accounts, shared workspaces, team
permissions or remote access interface, and it opens no network port of its own. It communicates
with a locally running llama-server. Web access is optional and explicitly enabled per
conversation. File access is restricted and controlled by the user.

**Small and fast.** AIcove doesn't need a browser engine and an entire web application stack to
display a conversation. It starts at once, uses few resources and leaves your memory and
processing power available for the models that actually need them.

**Personas before models.** You choose who you want to talk to, not which model you want to
operate. Each persona has its own identity, knowledge, memories and conversation history. The
underlying model can change without losing that history.

**Your files, your control.** Conversations, persona definitions, memories and notes live in
ordinary, readable files. Open them in your favourite editor, back them up with rsync or move
them to another machine. Nothing is locked away in an opaque application database. Permanent
memories are accepted by you, not silently decided by the model.

We aren't trying to recreate every feature of Open WebUI, SillyTavern or the growing collection
of AI platforms. AIcove is deliberately designed for a narrower purpose: giving one person a
fast, private, portable and comfortable environment for their local AI personas.

We believe software should serve its user, not require its user to administer an increasingly
complicated software platform.

**Your RAM is for your models, not your chat interface.**

## What it does

- **Chat**: pick a persona and talk. Its model starts when needed; chats are files in the
  persona's folder, with a title you give them, and the History finds them again. Thinking is
  shown folded, Markdown and code are rendered. Per chat: style, thinking, length, web search,
  pictures, voice. Long chats are summarised; a persona keeps facts between chats (only the
  ones you accept) and can have knowledge: files of this machine it works from (Add… in its
  knowledge window).
- **Machines**: a persona may look at this computer and the machines in your `~/.ssh/config`
  (persona window → Machines): system, packages, ports, programs, files and logs. Keys, passwords
  and VPN files are never read. It only looks, unless you allow commands; then each one shows you
  the exact command and waits for your yes. Root never: it gives you the command.
- **Personas**: a name, a face, a prompt, the models it likes, its own settings. It starts with
  three: **Buddy**, a friendly assistant who doesn't make things up, **Balthazar the
  Unsupervised**, an ancient, grumpy and savage wizard, and **Scotty**, a Scottish chief engineer
  who keeps an eye on your machines (he only looks; the commands are yours to run).
- **Pictures and voice** (optional): pictures made by an image server (stable-diffusion.cpp's
  sd-server, or AUTOMATIC1111 / Forge), answers read aloud by a voice server
  ([voxcpm-voices](https://github.com/overcatbe/voxcpm-voices)). See below.
- **Jobs**: a persona's task that runs on its own, now or on a schedule (cron runs it, without
  a window), and tells you when it's done, e.g. a news digest every morning.
- **Writing**: long texts (a novel, a fic) as projects of chapters. Import from pasted text,
  HTML, PDF or Markdown; talk with a persona about the open chapter, its changes come into the
  text to take or leave; a story memory (chapter notes, cast, threads, your style and plans) that
  goes along with every question; export to Markdown, text, HTML, EPUB or Word, and Copy for AO3.
- **File access for models**: a persona can be allowed to read files (system files too) and to
  write text files in folders you name, each change only after your OK. No commands.
- **Other machines**: models, image servers, voices and search on another computer (a GPU box),
  used from this one through ssh. See below.
- **Settings**: Models (the ones on this machine and on your other machines, Hugging Face
  search and downloads), Machines (your other computers), Pictures, Voice and Search (SearXNG).

It does not contain llama.cpp. Install it yourself; Settings → Models points at it.

**How to use it, step by step: [the guide](docs/guide.md).**

## Install

From the [Releases page](https://github.com/overcatbe/aicove/releases), the package for your
system:

| System | File | Install (as root) |
|---|---|---|
| Slackware (-current) | `aicove-1.41-x86_64-1_SBo.txz` | `installpkg aicove-1.41-x86_64-1_SBo.txz` |
| Debian 13, Ubuntu and the like | `aicove_1.41_amd64.deb` | `apt install ./aicove_1.41_amd64.deb` |
| Arch, Manjaro | `aicove-1.41-1-x86_64.pkg.tar.zst` | `pacman -U aicove-1.41-1-x86_64.pkg.tar.zst` |

A newer version later: the same with `upgradepkg` (Slackware), or the same command again.
Slackware 15.0 builds it with the SlackBuild (`aicove-1.41.SlackBuild.tar.gz` on the same page,
its README says how).

Or from the source: a C compiler, meson and ninja, and the libraries of X11 (libX11, libXi,
libXft, libXrender, libXcomposite, fontconfig), libpng, libjpeg, libwebp and D-Bus. Every
desktop Linux has them.

    git clone https://github.com/overcatbe/aicove.git
    cd aicove
    meson setup build --prefix=/usr
    ninja -C build
    sudo ninja -C build install

To try it without installing: `build/aicove`.

It installs `aicove`, its menu entry and icon, its icons (`/usr/share/aicove`), the two personas
it starts with and its man page (`man aicove`). It needs curl (every system has it) and, for other
machines, ssh.

The first start makes `~/AIcove` with Buddy, Balthazar and Scotty in it. Settings → Models finds
llama-server and your models by itself (`~/models`, `~/llama.cpp`, LM Studio's and llama.cpp's
folders …), or **Find models…** gets one from Hugging Face; **+** adds a model, **▷** starts it.

### Uninstall

    removepkg aicove          (Slackware)
    apt remove aicove         (Debian, Ubuntu)
    pacman -R aicove          (Arch)
    sudo ninja -C build uninstall    (built from the source)

Your personas, chats and stories stay in `~/AIcove`, the settings in `~/.config/aicove`: delete
them yourself if you want them gone.

### Getting llama.cpp

AIcove runs the models with llama.cpp's `llama-server`; it is not part of AIcove. Install it the
way [llama.cpp describes](https://github.com/ggml-org/llama.cpp/blob/master/docs/install.md)
(Homebrew, Nix, conda-forge), take a ready build from its
[Releases page](https://github.com/ggml-org/llama.cpp/releases), or
[build it yourself](https://github.com/ggml-org/llama.cpp/blob/master/docs/build.md). Then point
Settings → Models at `llama-server` (empty: the one in your PATH).

The builds differ in how they talk to the graphics card. Pick the one for yours:

- **CUDA** for NVIDIA. The fastest there.
- **ROCm** for AMD. Often the fastest on AMD, but needs AMD's ROCm installed.
- **SYCL** for Intel graphics.
- **Vulkan** works on all three. Vulkan is a standard graphics interface, not an AMD thing: the
  normal drivers of NVIDIA, AMD and Intel all speak it, so there is nothing extra to install.
  It is the safe choice when unsure, or when the vendor's own build gives trouble; on NVIDIA
  and AMD the vendor's build is usually somewhat faster.
- **CPU** without a graphics card. It works, only slower.

### What can I run?

Whatever fits in your memory. A model file is about as big as the memory it needs, plus 1–3 GB
for the conversation. Rough sizes for common hardware (rules of thumb, not measurements):

| Your machine | Comfortable model files |
|---|---|
| 8 GB graphics card | up to ~6 GB (about 7–9B models at Q4–Q6) |
| 12–16 GB graphics card | up to ~12 GB (about 14–24B) |
| 24 GB graphics card | up to ~20 GB (about 32B) |
| No graphics card, 32–64 GB RAM | "MoE" models with few active parameters (such as 30B-A3B) run usefully on the CPU |
| Unified memory, 96–128 GB (NVIDIA DGX Spark, AMD Ryzen AI Max, Apple) | the big ones: 70–120B and more |

A model that doesn't fit the graphics card can run partly from normal RAM: it still works, just
slower. **Find models…** shows each file's size before it downloads, so pick one that fits.
Which models are good changes every month; the sizes don't.

### Other machines

Put the big models on a GPU box and use them from the laptop: AIcove starts a model on another
computer and chats with it from yours, through an ssh tunnel, so the chat doesn't know the
difference. The same for image servers, voices and search.

Settings → Machines lists every `Host` in your `~/.ssh/config`; **+** puts one into AIcove.
**Add a machine…** connects a new one: its key is shown to compare, AIcove's own key is put there
(that machine's password is asked once and never kept), and a `Host` goes into `~/.ssh/config`.
The other machine needs an ssh server and one of these:

- **AIcove** (or [slynx](https://github.com/overcatbe/slynx)) with its models set up: everything,
  started and stopped from here.
- **Only a server that runs there by itself**: llama-server, LM Studio or Ollama (each of their
  models shows up), AUTOMATIC1111 / Forge / sd-server, voxcpm-voices, SearXNG. It's used as it
  is, never started or stopped from here.

Nothing goes over the network unencrypted, and AIcove opens no port of its own.

## Coming from the Python version

AIcove 1.0 replaces the Python version (0.3 and older); both use `~/AIcove`. What to do:

1. **Close the old AIcove.** If you want a safety copy first: `cp -a ~/AIcove ~/AIcove-old`.
2. **Remove the old program** (its `install.sh` made these three; the folder you cloned it into
   too):

       rm -f ~/bin/aicove ~/.local/bin/aicove
       rm -f ~/.local/share/applications/aicove.desktop
       rm -f ~/Desktop/AIcove.desktop
       rm -rf ~/aicove           (wherever you cloned it)

   PyQt6, python-markdown and Pygments were installed for it; remove them with your package
   manager if nothing else needs them.
3. **Install AIcove 1.0** (above).

What carries over by itself:

- **Personas** (`~/AIcove/personas/`: `persona.txt`, the picture, knowledge, notes) and your
  **stories** (`~/AIcove/writing/`): as they are.
- **Tools** (`~/.config/aicove/tools/`): the same files; image servers, voices and SearXNG show
  in Settings → Pictures, Voice and Search.

What to do by hand:

- **Models**: the old *launchers* are the new *models*, the same files. Rename the folder:
  `mv ~/.config/aicove/launchers ~/.config/aicove/models`. Launchers that ran on another machine
  (`host:`) aren't needed any more: put that machine into Settings → Machines instead.
- **Settings**: `~/.config/aicove/config.toml` isn't read any more. llama-server and the models
  folder are found by themselves; if not, set them in Settings → Models.
- **Agents** became **jobs**, which belong to a persona: make them again with the clock button.
  The old `~/AIcove/agents/` stays where it is.
- **Old chats** in Python's format don't open; the new version starts fresh. They stay in the
  folder.
- **The git sync** of `~/AIcove` is gone: back it up the way you back up the rest of your home.

## Where things are

| What | Where |
|---|---|
| Personas, their chats, jobs, knowledge and notes | `~/AIcove/personas/<persona>/` |
| Stories (Writing) | `~/AIcove/writing/` |
| What personas may read and write | `~/AIcove/access.txt` |
| Words no persona may use | `~/AIcove/never.txt` |
| Settings (models, machines, picture and voice servers) | `~/.config/aicove/` |
| Logs (llama-server's too), downloads | `~/.cache/aicove/` |
| Window sizes and such | `~/.local/state/aicove/` |

All plain text, all yours to edit by hand.

## Voices, pictures and listening (optional)

All three are servers of their own that AIcove starts when needed; set them up in
Settings → Pictures, Settings → Voice and Settings → Listen. Servers already running on their usual ports
(ComfyUI, AUTOMATIC1111 / Forge, Fooocus, Coqui TTS, Kokoro) are found there too.

- **Pictures**: [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp)'s
  sd-server, llama.cpp's sibling for images (AUTOMATIC1111 and Forge work too). A folder of LoRAs
  (`~/loras`) gives personas their own faces.
- **Voice**: [voxcpm-voices](https://github.com/overcatbe/voxcpm-voices), a VoxCPM2 voice
  server: pick, tune and keep voices, and a persona names the one it speaks with.
- **Listen**: [whisper.cpp](https://github.com/ggml-org/whisper.cpp)'s whisper-server turns what
  you say into text. Hold the microphone beside Send, talk, let go: the words land in the message
  field, nothing is sent by itself. It records with PipeWire's `pw-record` (else ALSA's `arecord`).

### Setting up Listen

1. Build whisper.cpp (Vulkan works on NVIDIA, AMD and Intel; `-DGGML_CUDA=1` instead for CUDA on
   NVIDIA, nothing for the CPU only):

   ```
   git clone https://github.com/ggml-org/whisper.cpp ~/src/whisper.cpp
   cd ~/src/whisper.cpp
   cmake -B build -DGGML_VULKAN=1
   cmake --build build -j --config Release
   ```

2. Get a model. large-v3-turbo, quantised, is about 550 MB, fast and good:

   ```
   sh ./models/download-ggml-model.sh large-v3-turbo-q5_0
   ```

3. Make it one of AIcove's tools: a file `~/.config/aicove/tools/whisper.txt` with

   ```
   name: Whisper
   group: AI helpers
   description: Speech to text for the chat's microphone
   start: exec build/bin/whisper-server -m models/ggml-large-v3-turbo-q5_0.bin -l en --host 127.0.0.1 --port 7880
   folder: ~/src/whisper.cpp
   address: http://127.0.0.1:7880
   stop_everything: yes
   ```

   `-l en` is for English; `-l auto` lets it find the language itself, or name yours (`-l de`).
   Settings → Listen shows it, and the microphone starts it on the first press. A whisper-server
   on another machine of yours works too (Settings → Machines).

## From a terminal

The window is the program; these are for cron, scripts and other machines.

    aicove                        the window
    aicove --open P/CHAT          persona P's saved chat (in the AIcove that runs)
    aicove --job P/J              run persona P's job J now, without a window (cron does)
    aicove --cron-sync            write the jobs into your crontab again
    aicove --choose file|folder|save START [NAME]   AIcove's file chooser; the path on stdout
    aicove --ai info | start [--keep] ID | stop ID   what another machine asks over ssh

## Code

| Folder | Has |
|---|---|
| `src/aicove/` | the program: chat, personas, jobs, Writing, pictures, voice, the file chooser |
| `src/settings/` | the Settings window and its pages (Models, Machines, Pictures, Voice, Search), starting llama-server |
| `lib/` | the toolkit (from [slynx](https://github.com/overcatbe/slynx)): windows, widgets, themes, icons; linked into the program |
| `data/` | the icons, the personas it starts with, the man page |
| `slackware/`, `debian/`, `packaging/arch/` | the packages; `.github/workflows/release.yml` builds them for every release |

## License

AIcove is free software under the [GNU GPL v3](LICENSE) or later, with three additional
terms under its section 7 (see [NOTICE](NOTICE)):

- **Credit stays**: every copy, changed or not, keeps "AIcove, originally by overcat.be
  (https://aicove.dev)" in its documentation and wherever it names its authors.
- **Changes are marked**: a modified version says it is changed and doesn't claim to be AIcove.
- **Forks get their own name**: the license gives no rights to the name "AIcove" or its logo.
  A modified version needs another name and logo; unmodified copies may keep them.

So you may use, study, change and share AIcove freely, and what you build on it stays free too.
