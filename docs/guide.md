# Using AIcove

## First steps

### 1. llama.cpp

AIcove doesn't run models itself: llama.cpp's `llama-server` does, and you install it once.
[llama.cpp's install guide](https://github.com/ggml-org/llama.cpp/blob/master/docs/install.md)
has packages and builds for every system; with an NVIDIA or AMD graphics card, take the build for
it (CUDA, ROCm or Vulkan), or answers come slowly.

AIcove finds `llama-server` by itself in your PATH and the usual places. Not found: **Settings →
Models**, at the bottom **llama-server → Choose…** and pick the file.

### 2. A model

A model is one big file ending in `.gguf`. Open **Settings → Models**:

- AIcove lists every GGUF file it finds: `~/models`, LM Studio's and llama.cpp's folders. Yours
  are somewhere else: **Models folder → Choose…** at the bottom.
- No model yet: **Find models…** searches Hugging Face. It shows each file's size before it
  downloads.

**Which one fits?** Whatever fits in your memory. A model file is about as big as the memory it
needs, plus 1–3 GB for the conversation. Rough sizes for common hardware (rules of thumb, not
measurements):

| Your machine | Comfortable model files |
|---|---|
| 8 GB graphics card | up to ~6 GB (about 7–9B models at Q4–Q6) |
| 12–16 GB graphics card | up to ~12 GB (about 14–24B) |
| 24 GB graphics card | up to ~20 GB (about 32B) |
| No graphics card, 32–64 GB RAM | "MoE" models with few active parameters (such as 30B-A3B) run usefully on the CPU |
| Unified memory, 96–128 GB (NVIDIA DGX Spark, AMD Ryzen AI Max, Apple) | the big ones: 70–120B and more |

A model that doesn't fit the graphics card can run partly from normal RAM: it still works, just
slower. Which models are good changes every month; the sizes don't.

**Starting it:** **▷** next to the file starts it as it is. Above the list it then says which
model runs, with **Stop** next to it. Better: **+** makes it one of *your models*, with a name and
its own settings:

- **Context**: how much of the chat the model keeps in mind at once. Bigger needs more memory.
- **GPU layers**: how much of the model goes on the graphics card. **all**: everything (fastest);
  **auto**: llama-server decides; a number: only that many layers, the rest in RAM (for a model
  that doesn't fit).
- **Eyes**: for a model that can see pictures, its extra file (mmproj).

**Stop a model nobody uses** (under the list): a model sits on a lot of memory; AIcove stops it
after that many minutes without a chat, and starts it again when you write.

### 3. Chat

Pick a persona on the left (**Buddy** is there to start with), write, press **Enter**. Above the
chat you see the model the persona runs on; **Start** starts it, and so does typing. The first
answer takes a moment while the model loads.

## The window

At the top, the menu bar:

- **Personas**: shows or hides the list of personas.
- **Writing**: long texts, chapter by chapter.
- **Jobs**: what all your personas do on a schedule.
- **Settings**: models, other machines, pictures, voice, search, never write.

Above the chat, the persona you picked: **Edit**, **New chat**, **Delete** (this chat),
**Chats** (its saved chats), **Jobs** (its own), **Knowledge**.

At the bottom, a strip with what just happened. Something doesn't work: the reason is usually
there.

## Chatting

- **Enter** sends, **Shift+Enter** makes a new line, **Escape** stops an answer.
- Under each message: copy, edit, delete; under an answer also **again** (another answer).
- Under the chat, for this chat only: **Web** (it may search the web), **Pictures** (it may paint),
  **Voice** (answers read aloud), **Thinking** (it thinks before it answers; slower, often
  better). **Length** and **Style** of the answers.
- Every chat is saved by itself, after every message. Give it a title in the field next to the
  persona's name; **Chats** finds it again later.
- A long chat: when it fills most of what the model can keep in mind, the older part is
  summarised. The summary shows above the chat as **So far**; edit or drop it there.

## Your first persona

A persona is someone you chat with: a name, a face, how it talks, what it knows.

1. **+ New** under the list of personas, type its name, **Make**.
2. **Edit** above the chat opens its window:
   - **Name and picture**: a face makes it easier to find (PNG, JPEG, WebP).
   - **Prompt**: who it is and how it talks, in your words. For example:
     *You are Ada, a patient programming teacher. You explain step by step, with short examples,
     and you ask before you assume.*
   - **Memory**: what it should always know: about you, the story so far, its world, style and
     rules. One memory per line.
   - **Model**: the models it prefers. It starts on the first of them.
   - **Settings**: temperature (higher: freer, lower: more exact), thinking and the rest, **for all
     models** or **for one model only**. They win over the model's own; empty means the model's.
   - **Voice** and **LoRA** (its face in pictures), if you use them.
   - **Files**: whether it may read this machine's files, or write too, asking you before every
     change.
3. **Save**. Then pick it on the left and say hello.

Right-click a persona in the list: **Edit…**, **Duplicate…** (a copy to change), **Delete…**.
Each persona is a folder of plain text files in `~/AIcove/personas/`, so you can also change it by
hand.

## Knowledge

**Knowledge** gives a persona its own material: text, Markdown, PDF, EPUB or Word files. **Add…**
in its window, or drop files on it. Small enough, all of it goes with every chat; more than that
(a book), and the persona looks things up in it when it needs to.

## A job, step by step

A job is a task a persona does on its own. Say, every morning at 7, the news on a topic:

1. Pick the persona, **Jobs** above the chat, **New job**.
2. **Name**: News. **When**: Daily, 07:00.
3. Tick **Web**, so it may search.
4. **Model**: the persona's model, or another.
5. **Task**, in words: *Look up today's news about open-source AI and sum it up in five short
   points, each with its source.*
6. **Save**. **Run now** tries it at once.

Each run becomes a chat of its own, in **Chats**. **Pause** stops a job until **Go on**. Jobs run
through cron, also when AIcove is closed: a model that isn't running is started for the job and
stopped again later. **Jobs** in the menu bar shows the jobs of all your personas.

## Writing

Long texts, a novel or a fic, as chapters:

1. **Writing** in the menu bar, **New project**, its name.
2. **New chapter**, and write. What you type is saved within a minute, and with **Ctrl+S**.
3. Already have the text: **Import…** takes pasted text or a file (HTML, an AO3 download, PDF,
   Markdown) and splits it into chapters at their headings.
4. Mark a chapter **Done** when it's finished.
5. **Export…** writes the chapters as Markdown, text, HTML, EPUB or Word; **Copy for AO3** copies
   one ready to paste.

**Keep versions (git)** keeps every version of a chapter. The projects are in `~/AIcove/writing/`.

## Other machines

A second computer with a better graphics card: **Settings → Machines** lists every `Host` in your
`~/.ssh/config`. Put one in use (**+**), and its models, image servers, voices and search show up
in Settings too, used through an ssh tunnel. **Add a machine…** connects a new one: its key
checked, AIcove's key put there, the password asked once and never kept.

## Pictures, voice, search

Optional, each a server of its own that you install:

- **Pictures**: an image server (stable-diffusion.cpp's sd-server, AUTOMATIC1111, Forge).
- **Voice**: a voice server that reads answers aloud.
- **Search**: SearXNG, for the web search.

Set them up in **Settings → Pictures, Voice, Search**; then switch them on per chat, under the
chat.

## Never write

**Settings → Never write**: words no persona may use, one a line. The model has to choose another
word. A phrase of several words can't be blocked.

## When something doesn't work

- **"llama-server: not found"** in Settings → Models: llama.cpp isn't installed, or not where
  AIcove looks. **Choose…** the file.
- **No models in the list**: no GGUF file in the places AIcove looks. **Models folder → Choose…**,
  or **Find models…**.
- **A model stops while starting**: usually too big for your memory. A smaller file (`Q4_K_M`, or
  a smaller model), fewer **GPU layers**, or a smaller **Context**. What llama-server said is in
  `~/.cache/aicove/llama-server.log`.
- **It stops in the middle of an answer**: out of memory; a smaller **Context** helps.
- **Answers are very slow**: the model runs on the processor. More **GPU layers**, a smaller model,
  or llama.cpp built for your graphics card.
- **The strip at the bottom** of the window says what went wrong, most of the time.

## Where your things are

| What | Where |
|---|---|
| Personas, chats, writing | `~/AIcove/` |
| Settings, your models | `~/.config/aicove/` |
| Logs (llama-server's too), downloads | `~/.cache/aicove/` |

All plain text. Back up `~/AIcove` and you have everything that's yours.
