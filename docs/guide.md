# Using AIcove

## First steps

1. **llama.cpp.** AIcove runs your models with llama.cpp's `llama-server`, which you install
   yourself: [how](https://github.com/ggml-org/llama.cpp/blob/master/docs/install.md).
2. **A model.** Open **Settings → Models**. AIcove finds `llama-server` and the GGUF files on your
   disk by itself (`~/models`, LM Studio's and llama.cpp's folders). Yours are somewhere else:
   **Models folder → Choose…** at the bottom.
   - **▷** starts a model as it is.
   - **+** makes it one of *your models*, with its own settings (see below).
   - No model yet: **Find models…** searches Hugging Face and downloads one.
3. **Chat.** Pick a persona on the left (Buddy is there to start with), write, press **Enter**.

## The window

At the top, the menu bar:

- **Personas**: shows or hides the list of personas.
- **Writing**: long texts, chapter by chapter.
- **Jobs**: what all your personas do on a schedule.
- **Settings**: models, other machines, pictures, voice, search, never write.

Above the chat, the persona you picked: **Edit**, **New chat**, **Delete** (this chat),
**Chats** (its saved chats), **Jobs** (its own), **Knowledge**.

## Chatting

- **Enter** sends, **Shift+Enter** makes a new line, **Escape** stops an answer.
- Under the chat: **Web**, **Pictures**, **Voice**, **Thinking** for this chat, **Length** and
  **Style** of the answers.
- Every chat is saved by itself. Give it a title in the field next to the persona's name.
- A long chat: when it fills most of what the model can hold, the older part is summarised. The
  summary shows above the chat as **So far**; edit or drop it there.

## Personas

**+ New** under the list makes one, **Edit** changes one. Everything is saved with **Save**:

- **Name and picture**
- **Prompt**: who it is and how it talks. Your words.
- **Memory**: About me, Story so far, World, Style and rules; one memory per line.
- **Model**: the models it prefers.
- **Settings**: temperature, thinking and so on, for all models or for one model only. They win
  over the model's own. Empty: the model's.
- **Voice** and **LoRA** (its face in pictures), if you use them.
- **Files**: whether it may read this machine's files, or write after asking you each time.

Each persona is a folder of plain text files in `~/AIcove/personas/`.

## Your models

**Settings → Models → +** (or ⚙ on one of yours): its **model file**, **eyes** (a model that can
see pictures), **context** (how much it can hold) and **GPU layers** (how much goes on the
graphics card). Under the list: stop a model nobody uses after a while, so it doesn't sit on your
memory.

## Knowledge

**Knowledge** gives a persona its own material: text, Markdown, PDF, EPUB or Word files. Small
enough, all of it goes with every chat; more than that, and the persona looks things up in it.

## Jobs

A job is a task a persona does on its own: daily, weekly, hourly, or once. **Jobs** above the chat
(+ New job) for this persona, **Jobs** in the menu bar for all of them. Each run becomes a chat of
its own, in **Chats**. They run through cron, also when AIcove is closed.

## Writing

Projects of chapters: a chapter list on the left, the text on the right. What you type is saved
within a minute, and with **Ctrl+S**. **Import** takes pasted text or a file (HTML, PDF, Markdown)
and splits it into chapters.

## Other machines

**Settings → Machines** lists every `Host` in your `~/.ssh/config`. Put one in use, and its
models, image servers, voices and search show up here too, through an ssh tunnel. **Add a
machine…** connects a new one.

## Pictures, voice, search

Optional, each a server of its own: an image server (stable-diffusion.cpp's sd-server,
AUTOMATIC1111, Forge), a voice server, SearXNG for web search. Set them up in **Settings →
Pictures, Voice, Search**; then switch them on per chat under the chat.

## Never write

**Settings → Never write**: words no persona may use, one a line.
