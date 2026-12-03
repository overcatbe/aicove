<p align="center"><img src="assets/logo.svg" alt="AIcove" width="160"></p>

# AIcove

**[aicove.dev](https://aicove.dev)** · **[What's new](CHANGES.md)**

A desktop program for talking, writing and working with personas that run on your own models
([llama.cpp](https://github.com/ggml-org/llama.cpp)), on Linux. One user, one machine, no
browser and no server of its own: AIcove talks to llama-server on this machine.

Written in C on X11. One small program, nothing else to install. It looks like your desktop:
the colours and font of your GTK theme (XFCE, MATE, Cinnamon, GNOME …), of KDE Plasma, or of
slynx.

> **The Python version** (PyQt6, up to 0.3) lives on in the
> [`python-final`](https://github.com/overcatbe/aicove/tree/python-final) branch. AIcove's
> personas and stories open in the C version as they are.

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
  ones you accept) and can have a knowledge folder.
- **Personas**: a name, a face, a prompt, the models it likes, its own settings. It starts with
  two: **Buddy**, a friendly assistant who doesn't make things up, and **Balthazar the
  Unsupervised**, an ancient, grumpy and savage wizard.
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
- **Settings**: Models (the ones on this machine and on your other machines, Hugging Face
  search and downloads), Machines (your other computers), Pictures, Voice and Search (SearXNG).

It does not contain llama.cpp. Install it yourself; Settings → Models points at it.

## Install

Needs a C compiler, meson and ninja, and the libraries of X11 (libX11, libXi, libXft,
libXrender, libXcomposite, fontconfig), libpng, libjpeg, libwebp and D-Bus. Every desktop
Linux has them.

    git clone https://github.com/overcatbe/aicove.git
    cd aicove
    meson setup build --prefix=/usr
    ninja -C build
    sudo ninja -C build install

It installs `aicove`, its menu entry and icon, its themes and icons (`/usr/share/aicove`) and
the two personas it starts with. To try it without installing: `build/aicove`.

The first start makes `~/AIcove` with Buddy and Balthazar in it. Settings → Models finds your
models by itself (`~/models`, LM Studio's and llama.cpp's folders), or **Find models…** gets one
from Hugging Face; **+** adds a model, **▷** starts it.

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

### A big machine somewhere else

AIcove can start a model on another computer and chat with it from yours: put the big models on
a GPU box, and use them from the laptop. That machine needs AIcove (or slynx) and its models
set up there, and yours an ssh key for it that works without a password (`ssh gpubox true` must
just work). Settings → Machines lists every `Host` in `~/.ssh/config`; **+** puts one into AIcove, and
**Add a machine…** connects a new one (its key checked, AIcove's own key put there with its password,
asked once and never kept, a `Host` added to `~/.ssh/config`). Its
models show up in the list, run there, and come to this machine through an ssh tunnel, so the
chat doesn't know the difference.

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

## Voices and pictures (optional)

Both are servers of their own that AIcove starts when needed; set them up in
Settings → Pictures and Settings → Voice. Servers already running on their usual ports
(ComfyUI, AUTOMATIC1111 / Forge, Fooocus, Coqui TTS, Kokoro) are found there too.

- **Pictures**: [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp)'s
  sd-server, llama.cpp's sibling for images (AUTOMATIC1111 and Forge work too). A folder of LoRAs
  (`~/loras`) gives personas their own faces.
- **Voice**: [voxcpm-voices](https://github.com/overcatbe/voxcpm-voices), a VoxCPM2 voice
  server: pick, tune and keep voices, and a persona names the one it speaks with.

Not yet: talking to AIcove (speech to text).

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
| `data/` | the themes, the icons, the personas it starts with |

## License

AIcove is free software under the [GNU GPL v3](LICENSE) or later, with three additional
terms under its section 7 (see [NOTICE](NOTICE)):

- **Credit stays**: every copy, changed or not, keeps "AIcove, originally by overcat.be
  (https://aicove.dev)" in its documentation and wherever it names its authors.
- **Changes are marked**: a modified version says it is changed and doesn't claim to be AIcove.
- **Forks get their own name**: the license gives no rights to the name "AIcove" or its logo.
  A modified version needs another name and logo; unmodified copies may keep them.

So you may use, study, change and share AIcove freely, and what you build on it stays free too.
