# What's new

## 1.41

- **Machines for personas**: in the persona window, Machines lists this computer and the machines
  in your `~/.ssh/config`. A persona with machines ticked looks at them by itself: the system,
  packages, ports, programs, files and logs. Keys, passwords, browser profiles and VPN files are
  never read, wherever they are. It only looks, unless you set it to "Look, and commands after your
  yes": then every command shows you exactly what will run and waits for your yes. Root never: it
  gives you the command. Jobs only look. Other machines are reached with AIcove's own key (Make its
  key, Copy its line for `~/.ssh/authorized_keys` there), which can't forward anything; your own
  keys are never offered. Every call is logged in `~/.local/state/aicove/machines.log`.
- **No fixed number of tool rounds**: a persona may use as many tools as an answer needs (it was 6).
  When its tool results fill 70 % of the model's context, the older ones are summed up and it goes
  on; at 90 % it answers with what it has. A grey line in the chat says so. Jobs too.
- **Scotty** is a new starter persona: a Scottish chief engineer who keeps an eye on your machines.

- **Stop all is back** (the Python AIcove's Stop everything): in the top bar and at the right of
  the Settings tabs. It stops the model and every helper marked "Stop all stops it too" (pictures,
  voice …); the tools' `stop_everything: yes` lines count again.
- **Pictures and the model share the GPU properly**: a helper marked `not_with_model: yes` (a tick
  in the tool's window) stops the model before it starts, so it gets the GPU's memory instead of
  falling back to the CPU; loading a model stops such helpers. When a picture put the model away in
  the middle of an answer, the same model starts again and the answer goes on (jobs too).
- **Thinking isn't thrown away any more**: an answer that only thought (you pressed Stop, or the
  Length ran out while it was thinking) stays with its thinking, a short note and "answer again"
  under it. Your last message that got no answer has "answer again" too.
- **Other machines are easy to find**: Models, Pictures, Voice and Search start with a line saying
  which other machines are in use ("Also from other machines: 🖥 box") or "none in use", and a
  Machines… button beside it. Machines stay off until you press + in that tab.
- **Listen: talk instead of typing.** Hold the microphone beside Send, talk, let go: your words land
  in the message field (never sent by themselves). Speech to text is whisper.cpp's whisper-server, a
  tool in the new Settings → Listen tab, started on the first press; another machine's works too.

## 1.4

- **Windows fit the screen and keep their size**: the Jobs window asked for 1490 px at any scale, so
  on a small screen or a high DPI it came up bigger than the monitor, and back at that size every
  time. Every window now opens inside the screen's free area (one that doesn't fit at 90 % of it),
  and Jobs, Settings, Writing, History, Knowledge, Memory, the file chooser and the main window
  open at the size they had when you closed them (~/.config/aicove/windows).
- **A model gets to finish**: the idle stop (10 minutes by default) counted from Send, so a model
  that read or thought longer than that was stopped halfway and no answer came. A model with an
  answer open counts as busy now: reading a long text, thinking or writing.

## 1.0.1

- **A menu bar** at the top: Personas, Writing, Jobs and Settings, each with its icon, in the
  system's style.
- The persona's buttons have their names: Edit, New chat, Delete, Chats, Jobs, Knowledge.
- **Never write** is a tab in Settings now.

## 1.0.0: AIcove in C

AIcove is now a native X11 program in C: one small program, no Python, no Qt. The Python version
(up to 0.3) is no longer supported; it stays in the `python-final` branch. Coming from it: see
the README.

- **Packages** for Slackware, Debian 13 / Ubuntu and Arch on the Releases page, a SlackBuild, a
  man page (`man aicove`).
- **Same folders**: personas, chats and stories in `~/AIcove`, settings in `~/.config/aicove`.
  Personas (`persona.txt` and their picture), stories and tools carry over as they are.
- **Settings** is a window of its own: Models, Machines, Pictures, Voice and Search.
  llama-server and the models folder are found by themselves.
- **Machines**: your other computers (from `~/.ssh/config`). Their models, image servers, voices
  and search show up in Models, Pictures, Voice and Search and come here through an ssh tunnel:
  with AIcove or slynx there, started and stopped from here; or servers that run there by
  themselves (llama-server, LM Studio, Ollama, Forge, SearXNG …), used as they are. **Add a
  machine…** connects a new one (its key checked, AIcove's key put there, the password asked
  once and never kept). In the chat, Pictures and Voice: here, or on another machine.
- **Looks like your desktop**: the colours and font of your GTK or KDE theme, or slynx's theme on
  slynx, followed live.
- **Knowledge** in a window of its own per persona: its files, Add…, into the trash.
- **Jobs** belong to a persona now and replace the agents.
- Its own file chooser, so it needs no file manager.

## Since v0.3

**First start**
- Saving the Settings tab for the first time makes Assistant and Buddy at once, no restart.
  Until then the Chat tab says to do that, and **Send** shows a warning instead of doing nothing.
- Switching **Pictures** on without an image server set up shows a warning saying what is missing.
- Light themes: grey text (hints, model names, thinking, seeds) no longer goes white on white.

**Personas**
- The example persona is now **Buddy**, a friendly companion with a short prompt, instead of
  the grumpy wizard. Write your own: a persona with a character of its own is worth the effort.

**Memory**
- A loaded model and the image server can stop by themselves when nobody uses them, so they
  don't sit on your memory for days: Settings tab, **Unload after** (Models) and **Pictures
  idle** (Programs), in minutes. Unused means no answer, no Writing and no agent run in that
  time. Both load again when needed. Off ("never") until you set them.

**Passwords**
- Entries have a **type**, the top folder: web, mail, social, shopping, finance, gov, games,
  media, app, wifi, pc, server, db, vpn, crypto, other. The list is grouped by type with
  headings that fold away, the menu above it shows one type, and the form has a type menu.
- **More → Import CSV** brings in a browser or password-manager export: the logins are listed
  without their passwords, each with a type guessed from its site, to untick, retype or rename;
  then they are encrypted and committed at once, and the CSV can be shredded.

**Pictures**
- The persona writes the image model's whole prompt itself: from your one-line request and what
  the chat is about, 150-250 words with the camera, depth in layers, named light with a warm/cold
  contrast, and the important things in the middle of the frame (pictures often get cropped at
  the top and bottom). What you asked for stays as you said it, and there is no text in the
  picture unless you ask for it. Same image model, much better pictures.
- **A persona's own face.** Give it a LoRA trained on the Z-Image model (Personas tab, **LoRA**,
  with its trigger word; the files go in the LoRA folder, `~/AIcove/loras/`). When the persona is
  in the picture itself, it describes itself as its instructions say and the picture is made with
  its LoRA, so it looks like itself every time. The image tool needs
  `--lora-model-dir "$AICOVE_LORAS"` on its start line.
- **Seeds.** Every picture shows its seed underneath; the persona can give it back to remake a
  picture with small changes and keep its composition.
- **16:9 by default.** The shapes are now wide (1344×768, the default), square, portrait,
  landscape and wide-hd (Full HD 1920×1088, only when asked). The image model was trained at
  about one megapixel, so Full HD often stretches bodies or doubles heads; the normal shapes stay
  near that size.
- **Face fix for small faces.** In full-body and wide pictures faces are tiny and come out mushy.
  Start the image server with a face detector (`--ad-model face_yolov8n.safetensors`) and every
  picture with a LoRA gets a second pass that paints each small face again at 512×512 and blends
  it back; close-ups are left alone. Without the detector nothing changes.
- **Documentation:** setting up the face detector and keeping other people in a picture from
  getting the persona's face (Documentation tab, Chat).

**Sync**
- Fetch and push may take up to 15 minutes, for big LoRA files in the AIcove folder.

**Chats**
- **Delete** removes a chat for good, with its audio and pictures (no trash any more).
- **No more blinking** while an answer comes in: only the answer is redrawn, not the whole chat,
  and you can scroll up and read while it writes; it follows the answer only while you are at
  the end.
- If an answer finishes while you are reading further up, nothing jumps: the persona's picture
  shows a **↓**, and a click on it goes to the start of the answer.

**Writing**
- The persona's picture is next to its name in the talk panel, with the ring that pulses while
  the model thinks, writes or loads.
- After Accept, Decline or Edit the cursor goes on to the next change. Accept all / Decline all
  ask only until you have decided a change by hand; after that they take the rest.
- **New chapter** goes at the end, not after the selected one.

## v0.3 (2026-10-25)

A lot was reworked since v0.22 (2026-10-19): agents stand on their own, personas keep settings per model,
the Writing tab learned to work chapter by chapter, and the Tools tab got groups.

**Agents**
- Agents stand on their own: a picture, an optional voice, files they read, no persona behind
  them. In the Chat tab they are below the personas (as `@name`) and know their reports.
- **Leads**: a run brings many headlines, each with why and one link, for you to pick from. A
  lead can follow up an earlier report.
- **Research…**: one topic in depth, older sources welcome. It shows source cards as it reads,
  then writes a dossier: what is solid, what is disputed, open questions, proposed articles and
  all sources. **Write articles…** has a persona write them from the dossier, facts only from
  its sources.
- **Write it with…** starts a Writing project from a report. Both it and **Work on it…** offer
  the persona you picked last time.
- Stories need articles from two sites, no front pages, at most three days old; the agent
  knows today's date.

**Chat**
- 👍/👎 under answers, counted per persona and model. **Again with…** answers the last question
  anew on another model.
- Personas keep their settings per model, one file per machine: **Keep for <model>**, and
  **Settings for:** on the Personas tab. **Clean up…** forgets models unused for 30 days.
- The model list offers every launcher, the persona's own on top.
- **Summarise** next to the context meter; read web pages and pictures are counted, so a chat
  is summarised before it overflows.
- A ring around the persona's picture pulses while the model thinks, writes or loads.
- Models with strict chat templates (Mistral Nemo, Gutenberg) no longer fail with "roles must
  alternate".
- The box you write in can be made taller, and stays so.

**Writing**
- One talk per chapter: go to another chapter and you get its talk. **New talk** starts afresh.
- A first prompt waits in the box on a chapter with no talk yet (`first-prompt.txt`, yours to
  change).
- **Cast…**: tick who is in the chapter, and only their cast entries go to the model, plus
  anyone you name in your message. Without a pick, the people named in the chapter go.
- When the story memory has to shrink, the chapter notes keep their facts.
- The talk sends as many recent messages as fit, so a long talk never overflows the model.
- A **Folder** button opens the project's folder.
- Fixed: a rewrite longer than the chapter crashed; many waiting changes froze the window.

**Tools**
- Groups: a `group:` line puts a tool under a heading; click a heading to fold it (it shows how
  many are running). The groups are yours to name.

**Everything else**
- Sync: the AIcove folder and its stories follow their git remote on their own.
- A SearXNG among your tools is started by the first web search.
- Fixed: AIcove could close when an agent's model came up; Save on a persona could land on the
  wrong one.
