package app.bloodytube.play

import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.annotation.OptIn
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.MimeTypes
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.DefaultHttpDataSource
import androidx.media3.datasource.FileDataSource
import androidx.media3.exoplayer.DefaultLoadControl
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.audio.AudioSink
import androidx.media3.exoplayer.drm.DrmSessionManagerProvider
import androidx.media3.exoplayer.hls.HlsMediaSource
import androidx.media3.exoplayer.mediacodec.MediaCodecSelector
import androidx.media3.exoplayer.source.ClippingMediaSource
import androidx.media3.exoplayer.source.MediaSource
import androidx.media3.exoplayer.source.MergingMediaSource
import androidx.media3.exoplayer.source.ProgressiveMediaSource
import androidx.media3.exoplayer.upstream.LoadErrorHandlingPolicy
import androidx.media3.session.LibraryResult
import androidx.media3.session.MediaLibraryService
import androidx.media3.session.MediaSession
import androidx.media3.session.SessionError
import app.bloodytube.MainActivity
import app.bloodytube.data.Account
import app.bloodytube.data.Keep
import app.bloodytube.data.Settings
import app.bloodytube.data.Side
import app.bloodytube.data.YouTube
import app.bloodytube.engine.*
import com.google.common.collect.ImmutableList
import com.google.common.util.concurrent.Futures
import com.google.common.util.concurrent.ListenableFuture
import com.google.common.util.concurrent.SettableFuture
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicBoolean

/** Owns the player, so sound goes on with the app closed or the screen off. */
@OptIn(UnstableApi::class)
class PlayerService : MediaLibraryService() {
    private var session: MediaLibrarySession? = null
    private var rebuild: Rebuild? = null

    override fun onCreate() {
        super.onCreate()
        val renderers = object : DefaultRenderersFactory(this) {
            override fun buildAudioSink(context: Context, enableFloatOutput: Boolean, enableAudioOutputPlaybackParams: Boolean): AudioSink? =
                super.buildAudioSink(context, enableFloatOutput, enableAudioOutputPlaybackParams)?.let { ListeningSink(it) }
        }.setMediaCodecSelector { mime, secure, tunnel ->
            // The emulator's own decoder draws at a wrong scale once a live stream changes size. Phones do not have it.
            MediaCodecSelector.DEFAULT.getDecoderInfos(mime, secure, tunnel).let { all -> all.filter { "goldfish" !in it.name }.ifEmpty { all } }
        }
        val player = ExoPlayer.Builder(this, renderers, Sources())
            .setAudioAttributes(AudioAttributes.Builder().setUsage(C.USAGE_MEDIA).setContentType(C.AUDIO_CONTENT_TYPE_MUSIC).build(), true)
            .setHandleAudioBecomingNoisy(true)
            .setWakeMode(C.WAKE_MODE_NETWORK)
            .setLoadControl(DefaultLoadControl.Builder().setBufferDurationsMs(20_000, 45_000, 500, 1_800).setTargetBufferBytes(24 shl 20).build())
            .setSeekBackIncrementMs(10_000).setSeekForwardIncrementMs(10_000)
            .build()
        player.addListener(object : Player.Listener {
            override fun onIsPlayingChanged(isPlaying: Boolean) { Sound.playing = isPlaying }
            // Shorts play only while the app is seen, also when the notification or headphones ask for more.
            override fun onPlayWhenReadyChanged(playWhenReady: Boolean, reason: Int) { if (playWhenReady && !Play.inSight && player.currentMediaItem?.mediaMetadata?.extras?.getBoolean("short") == true) player.pause() }
            // Paused for longer than a live stream can be wound back: go on with what is on now.
            override fun onPlayerError(error: PlaybackException) { if (error.errorCode == PlaybackException.ERROR_CODE_BEHIND_LIVE_WINDOW) { player.seekToDefaultPosition(); player.prepare() } }
            // Near the end of the queue, songs like the last one keep it going, also when the car skips.
            override fun onMediaItemTransition(mediaItem: MediaItem?, reason: Int) { if (reason != Player.MEDIA_ITEM_TRANSITION_REASON_REPEAT) this@PlayerService.rebuild?.fill(player) }
        })
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val made = Rebuild(packageName)
        rebuild = made
        session = MediaLibrarySession.Builder(this, player, made).setSessionActivity(open).build()
    }

    override fun onGetSession(info: MediaSession.ControllerInfo): MediaLibrarySession? = session

    override fun onTaskRemoved(rootIntent: Intent?) {
        val p = session?.player
        if (p == null || !p.playWhenReady || p.mediaItemCount == 0) stopSelf()
    }

    override fun onDestroy() {
        rebuild?.stop()
        session?.run { player.release(); release() }
        session = null
        super.onDestroy()
    }

    /** Addresses do not travel between the app and the session, so they are made again from the id. For the car it also answers what is here: home picks, likes, library, downloads by playlist, lyrics and search. */
    private class Rebuild(private val own: String) : MediaLibrarySession.Callback {
        /** An id no list knows. */
        private class Bad : Exception()

        /** What was shown already, by id, so asks that carry only an id get their words back. */
        private val seen = ConcurrentHashMap<String, MediaItem>()
        /** Search answers wait here until the car asks for them. */
        private val found = ConcurrentHashMap<String, List<MediaItem>>()
        /** The last children of each list, so play and shuffle reuse what was shown. */
        private val made = ConcurrentHashMap<String, List<MediaItem>>()
        /** YouTube Music homes, by mood key ("home" for the main one). */
        private val homes = ConcurrentHashMap<String, MusicHome>()
        /** Shelves of the homes, by the id the car was given. */
        private val shelves = ConcurrentHashMap<String, Shelf>()
        /** Covers of the mixes, for songs an album gives without one. */
        private val covers = ConcurrentHashMap<String, String>()
        /** The lyrics of the last song asked for. */
        @Volatile private var lyrics: Pair<String, Lyrics>? = null
        /** What the player has now, so the lyrics folder knows whose lines to show. */
        @Volatile private var now: String? = null
        /** True while more songs like the last one are being fetched. */
        private val filling = AtomicBoolean(false)
        private val net = CoroutineScope(SupervisorJob() + Dispatchers.IO)

        /** Only this app and the car's hosts browse what is here; other controllers keep the keys they had, without the shelves. */
        override fun onConnectAsync(session: MediaSession, controller: MediaSession.ControllerInfo): ListenableFuture<MediaSession.ConnectionResult> {
            val whole = controller.packageName == own || session.isAutoCompanionController(controller) || session.isAutomotiveController(controller)
            val result = MediaSession.ConnectionResult.AcceptedResultBuilder(session, controller)
            if (!whole) result.setAvailableSessionCommands(
                if (controller.isTrusted) MediaSession.ConnectionResult.DEFAULT_SESSION_COMMANDS else MediaSession.ConnectionResult.DEFAULT_UNTRUSTED_SESSION_COMMANDS,
            ) else if (controller.packageName != own) {
                // The car does not manage the queue: no queue button beside the transport controls.
                result.setAvailablePlayerCommands(MediaSession.ConnectionResult.DEFAULT_PLAYER_COMMANDS.buildUpon().remove(Player.COMMAND_GET_TIMELINE).build())
            }
            return Futures.immediateFuture(result.build())
        }

        /** Stops searches and radios still on their way when the service goes. */
        fun stop() { net.cancel() }

        /** When the queue nears its end, appends more songs like the last one so skipping always has a next. */
        fun fill(player: Player) {
            val count = player.mediaItemCount
            val index = player.currentMediaItemIndex
            if (count == 0 || index < count - 2 || !Settings.autoplay.value) return
            val last = player.getMediaItemAt(count - 1)
            if (!last.mediaId.startsWith("song:") || !filling.compareAndSet(false, true)) return
            net.launch {
                try {
                    val more = runCatching { YouTube.radio(last.mediaId.substringAfter(':')) }.getOrDefault(emptyList())
                    val next = more.map { song(it) }.map { it.buildUpon().setUri(Uri.parse("bt://" + it.mediaId.replace(':', '/'))).build() }
                    withContext(Dispatchers.Main.immediate) {
                        val have = HashSet<String>()
                        for (i in 0 until player.mediaItemCount) have += player.getMediaItemAt(i).mediaId
                        val add = next.filter { it.mediaId !in have }
                        if (add.isNotEmpty() && player.mediaItemCount > 0 && player.getMediaItemAt(player.mediaItemCount - 1).mediaId == last.mediaId) player.addMediaItems(add)
                    }
                } finally {
                    filling.set(false)
                }
            }
        }

        override fun onGetLibraryRoot(
            session: MediaLibraryService.MediaLibrarySession, browser: MediaSession.ControllerInfo, params: MediaLibraryService.LibraryParams?,
        ): ListenableFuture<LibraryResult<MediaItem>> = Futures.immediateFuture(LibraryResult.ofItem(folder("root", "BloodyTube"), params))

        override fun onGetItem(
            session: MediaLibraryService.MediaLibrarySession, browser: MediaSession.ControllerInfo, mediaId: String,
        ): ListenableFuture<LibraryResult<MediaItem>> =
            Futures.immediateFuture(known(mediaId)?.let { LibraryResult.ofItem(it, null) } ?: LibraryResult.ofError(SessionError.ERROR_BAD_VALUE))

        override fun onGetChildren(
            session: MediaLibraryService.MediaLibrarySession, browser: MediaSession.ControllerInfo, parentId: String, page: Int, pageSize: Int, params: MediaLibraryService.LibraryParams?,
        ): ListenableFuture<LibraryResult<ImmutableList<MediaItem>>> {
            now = session.player.currentMediaItem?.mediaId
            return aside {
                try {
                    val all = kids(parentId)
                    made.hold(parentId, all, 64)
                    LibraryResult.ofItemList(paged(all, page, pageSize), params)
                } catch (e: Bad) {
                    LibraryResult.ofError(SessionError.ERROR_BAD_VALUE)
                } catch (e: Throwable) {
                    LibraryResult.ofError(SessionError.ERROR_IO)
                }
            }
        }

        override fun onSearch(
            session: MediaLibraryService.MediaLibrarySession, browser: MediaSession.ControllerInfo, query: String, params: MediaLibraryService.LibraryParams?,
        ): ListenableFuture<LibraryResult<Void>> = aside {
            val hits = answers(query) ?: return@aside LibraryResult.ofError(SessionError.ERROR_IO)
            found.hold(query, hits, 64)
            session.notifySearchResultChanged(browser, query, hits.size, params)
            LibraryResult.ofVoid(params)
        }

        override fun onGetSearchResult(
            session: MediaLibraryService.MediaLibrarySession, browser: MediaSession.ControllerInfo, query: String, page: Int, pageSize: Int, params: MediaLibraryService.LibraryParams?,
        ): ListenableFuture<LibraryResult<ImmutableList<MediaItem>>> =
            Futures.immediateFuture(found[query]?.let { LibraryResult.ofItemList(paged(it, page, pageSize), params) } ?: LibraryResult.ofError(SessionError.ERROR_BAD_VALUE))

        override fun onAddMediaItems(
            session: MediaSession, controller: MediaSession.ControllerInfo, items: MutableList<MediaItem>,
        ): ListenableFuture<MutableList<MediaItem>> = aside {
            val words = items.firstNotNullOfOrNull { it.requestMetadata.searchQuery }?.takeIf { it.isNotBlank() }
            val single = items.singleOrNull()
            val whole: List<MediaItem> = when {
                words != null -> {
                    // The car's voice asks in words: what fits best plays, then songs like it.
                    val hit = answers(words)?.firstOrNull() ?: throw Trouble("Nothing found for \"$words\"")
                    listOf(hit) + if (Settings.autoplay.value) like(hit, controller) else emptyList()
                }
                single != null && (single.mediaId.startsWith("all:") || single.mediaId.startsWith("shuffle:")) -> {
                    // Play all and Shuffle stand for the whole list they head.
                    val parentId = single.mediaId.substringAfter(':')
                    val pieces = playable(parentId)
                    if (pieces.isEmpty()) throw Trouble("Nothing to play")
                    if (single.mediaId.startsWith("shuffle:")) pieces.shuffled() else pieces
                }
                single != null && single.mediaId.startsWith("lyric:") -> {
                    // A lyric line plays its song from that point on.
                    val parts = single.mediaId.removePrefix("lyric:")
                    val at = parts.substringAfterLast(':').toLongOrNull() ?: 0L
                    val song = known("song:" + parts.substringBeforeLast(':')) ?: forId("song:" + parts.substringBeforeLast(':')) ?: throw Trouble("Cannot play " + single.mediaId)
                    val sought = song.buildUpon().setClippingConfiguration(MediaItem.ClippingConfiguration.Builder().setStartPositionMs(at).build()).build()
                    listOf(sought) + if (Settings.autoplay.value) like(sought, controller) else emptyList()
                }
                else -> {
                    // Asks from outside carry only ids, so what was seen before stands in. The app's own items stay whole: they bring notes the screens read back.
                    val held = if (controller.packageName == own) items else items.map { if (it.mediaId.startsWith("song:") || it.mediaId.startsWith("video:")) known(it.mediaId) ?: it else it }
                    held + if (held.size == 1 && Settings.autoplay.value) like(held[0], controller) else emptyList()
                }
            }
            whole.map {
                if (!it.mediaId.startsWith("song:") && !it.mediaId.startsWith("video:")) throw Trouble("Cannot play " + it.mediaId)
                it.buildUpon().setUri(Uri.parse("bt://" + it.mediaId.replace(':', '/'))).build()
            }.toMutableList()
        }

        /** Work that asks the network runs aside; the future says when it is done. */
        private fun <T> aside(work: suspend () -> T): ListenableFuture<T> {
            val waiting = SettableFuture.create<T>()
            net.launch { runCatching { waiting.set(work()) }.onFailure { waiting.setException(it) } }
            return waiting
        }

        /** What is under [parentId], as the app arranges it. */
        private suspend fun kids(parentId: String): List<MediaItem> = when {
            parentId == "root" -> listOf(
                folder("home", "Home", "Picks made for your taste"),
                folder("liked", "Liked songs", if (Account.signedIn) "" else count(Keep.likedSongs.value.size, "song", "songs")),
                folder("library", "Library", "Playlists, albums and artists"),
                folder("downloads", "Downloads", count(musicDone().size, "song", "songs")),
                folder("lyrics", "Lyrics", "Lines of the song playing now"),
                folder("videos", "Videos", "Subscriptions and liked videos"),
            )
            parentId == "home" -> homeKids()
            parentId == "moods" -> moods().map { folder("mood:" + it.key, it.name) }
            parentId.startsWith("mood:") -> moodKids(parentId.substringAfter(':'))
            parentId.startsWith("hs:") -> shelfKids(parentId)
            parentId.startsWith("mix:") -> mixKids(parentId)
            parentId == "listen" -> withActions(parentId, Keep.heard.value.map { song(it) })
            parentId == "liked" -> withActions(parentId, liked().map { song(it) })
            parentId == "library" -> libraryKids()
            parentId == "downloads" -> downloadsKids()
            parentId == "singles" -> withActions(parentId, musicSingles().map { asSong(it) })
            parentId.startsWith("pack:") -> packKids(parentId)
            parentId == "lyrics" -> lyricKids()
            parentId == "videos" -> listOf(
                folder("subs", "Subscriptions", count(Keep.follows.value.size, "channel", "channels")),
                folder("vidliked", "Liked videos", count(Keep.likedVideos.value.count { it.kind == VideoKind.Video }, "video", "videos")),
                folder("vidheard", "History", count(Keep.watched.value.count { it.kind == VideoKind.Video }, "video", "videos")),
                folder("vdownloads", "Downloads", count(videoDone().size, "video", "videos")),
            )
            parentId == "subs" -> Keep.follows.value.map { folder("channel:" + it.id, it.title, "Channel", it.face.ifEmpty { it.still }) }
            parentId == "vidliked" -> withActions(parentId, Keep.likedVideos.value.filter { it.kind == VideoKind.Video }.map { video(it) })
            parentId == "vidheard" -> withActions(parentId, Keep.watched.value.filter { it.kind == VideoKind.Video }.map { video(it) })
            parentId == "vdownloads" -> videoDownloads()
            parentId == "vsingles" -> withActions(parentId, videoSingles().map { asClip(it) })
            parentId.startsWith("vpack:") -> videoPackKids(parentId)
            parentId.startsWith("channel:") -> {
                val all = runCatching { YouTube.page(parentId.substringAfter(':')).second.items.filter { it.kind == VideoKind.Video }.map { video(it) } }.getOrNull()
                    ?: throw Trouble("No channel")
                withActions(parentId, all)
            }
            else -> throw Bad()
        }

        /** Listen again, moods and the shelves YouTube Music makes from what the person hears. */
        private suspend fun homeKids(): List<MediaItem> {
            val out = mutableListOf<MediaItem>()
            val heard = Keep.heard.value
            if (heard.isNotEmpty()) out += folder("listen", "Listen again", count(heard.size, "song", "songs"), heard.first().coverAt(512))
            val home = runCatching { YouTube.home("") }.getOrNull()
            if (home != null) {
                homes.hold("home", home, 16)
                if (home.moods.isNotEmpty()) out += folder("moods", "Moods", count(home.moods.size, "mood", "moods"))
                out += shelfFolders(home.shelves, "home")
            }
            if (out.isEmpty()) throw Trouble("No home")
            return out
        }

        private suspend fun moods(): List<Mood> {
            homes["home"]?.takeIf { it.moods.isNotEmpty() }?.let { return it.moods }
            val home = runCatching { YouTube.home("") }.getOrNull() ?: throw Trouble("No moods")
            homes.hold("home", home, 16)
            return home.moods
        }

        private suspend fun moodKids(key: String): List<MediaItem> {
            val home = homes[key] ?: runCatching { YouTube.home(key) }.getOrNull()?.also { homes.hold(key, it, 16) } ?: throw Trouble("No mood")
            return shelfFolders(home.shelves, key)
        }

        private fun shelfFolders(all: List<Shelf>, scope: String): List<MediaItem> =
            all.filter { it.picks.isNotEmpty() }.mapIndexed { i, shelf ->
                val id = "hs:$scope:$i"
                shelves.hold(id, shelf, 200)
                val art = shelf.picks.firstNotNullOfOrNull { pick -> when (pick) { is Pick.Song -> pick.track.coverAt(512); is Pick.Of -> pick.card.coverAt(512) } }.orEmpty()
                folder(id, shelf.title, shelf.note, art, playlist = true)
            }

        private suspend fun shelfKids(id: String): List<MediaItem> {
            val shelf = shelves[id] ?: run {
                val rest = id.removePrefix("hs:")
                val scope = rest.substringBeforeLast(':', "home")
                val at = rest.substringAfterLast(':').toIntOrNull() ?: -1
                val home = homes[scope] ?: runCatching { YouTube.home(if (scope == "home") "" else scope) }.getOrNull()?.also { homes.hold(scope, it, 16) }
                home?.shelves?.filter { it.picks.isNotEmpty() }?.getOrNull(at)?.also { shelves.hold(id, it, 200) }
            } ?: throw Trouble("No shelf")
            val out = mutableListOf<MediaItem>()
            for (pick in shelf.picks) when (pick) {
                is Pick.Song -> out += song(pick.track)
                is Pick.Of -> {
                    covers.hold(pick.card.id, pick.card.cover, 300)
                    out += folder("mix:" + pick.card.id, pick.card.title, pick.card.by, pick.card.coverAt(512), playlist = true)
                }
            }
            return if (out.any { it.mediaId.startsWith("song:") }) withActions(id, out) else out
        }

        private suspend fun mixKids(id: String): List<MediaItem> {
            val cardId = id.removePrefix("mix:")
            val tracks = runCatching { YouTube.mix(cardId).tracks }.getOrNull() ?: throw Trouble("No mix")
            val cover = covers[cardId].orEmpty()
            return withActions(id, tracks.map { song(if (it.cover.isEmpty() && cover.isNotEmpty()) it.copy(cover = cover) else it) })
        }

        private suspend fun liked(): List<Track> =
            if (Account.signedIn) runCatching { YouTube.likes().tracks }.getOrElse { Keep.likedSongs.value } else Keep.likedSongs.value

        private suspend fun libraryKids(): List<MediaItem> {
            val cards = runCatching { YouTube.library() }.getOrNull() ?: throw Trouble("No library")
            // LM is the liked songs, which have their own row.
            return cards.filter { it.id != "LM" }.map { card ->
                covers.hold(card.id, card.cover, 300)
                folder("mix:" + card.id, card.title, card.by, card.coverAt(512), playlist = true)
            }
        }

        private fun musicDone(): List<Saved> = Saves.all.value.filter { it.side == Side.Music && it.step == Step.Done }

        private fun musicPacks(): List<Pack> = Saves.packs.value.filter { it.side == Side.Music }

        private fun Pack.songs(): List<Saved> {
            val here = musicDone().associateBy { it.id }
            return holds.mapNotNull { here[it] }
        }

        private fun musicSingles(): List<Saved> {
            val held = musicPacks().flatMapTo(HashSet()) { it.holds }
            return musicDone().filter { it.own || it.id !in held }
        }

        /** Downloads as the app shows them: playlists first, then the songs downloaded by themselves. */
        private fun downloadsKids(): List<MediaItem> {
            val out = mutableListOf<MediaItem>()
            for (pack in musicPacks()) {
                val inside = pack.songs()
                if (inside.isEmpty()) continue
                val note = listOf(pack.by, count(inside.size, "song", "songs")).filter { it.isNotEmpty() }.joinToString(" • ")
                out += folder("pack:" + pack.id, pack.title, note, inside.first().coverForCar(), playlist = true)
            }
            val singles = musicSingles()
            if (singles.isNotEmpty()) out += folder("singles", "Single songs", count(singles.size, "song", "songs"), singles.first().coverForCar(), playlist = true)
            return allActions("downloads", musicDone().size, videos = false) + out
        }

        private fun packKids(id: String): List<MediaItem> {
            val pack = musicPacks().firstOrNull { "pack:" + it.id == id } ?: throw Bad()
            return withActions(id, pack.songs().map { asSong(it) })
        }

        /** The lines of the song now playing; a timed line plays the song from that point on. */
        private suspend fun lyricKids(): List<MediaItem> {
            val playing = now?.takeIf { it.startsWith("song:") } ?: return emptyList()
            val id = playing.substringAfter(':')
            val words = runCatching { wordsFor(id) }.getOrNull() ?: throw Trouble("No lyrics")
            val out = mutableListOf<MediaItem>()
            val timed = words.lines.filter { it.text.isNotBlank() }
            if (timed.isNotEmpty()) timed.forEach { line ->
                val meta = MediaMetadata.Builder().setTitle(line.text).setSubtitle(clock(line.atMs)).setMediaType(MediaMetadata.MEDIA_TYPE_MIXED).setIsBrowsable(false).setIsPlayable(true).build()
                out += MediaItem.Builder().setMediaId("lyric:$id:${line.atMs}").setMediaMetadata(meta).build().also { remember(it) }
            } else words.text.lines().filter { it.isNotBlank() }.forEachIndexed { i, line ->
                val meta = MediaMetadata.Builder().setTitle(line.trim()).setMediaType(MediaMetadata.MEDIA_TYPE_MIXED).setIsBrowsable(false).setIsPlayable(false).build()
                out += MediaItem.Builder().setMediaId("line:$id:$i").setMediaMetadata(meta).build().also { remember(it) }
            }
            return out
        }

        private suspend fun wordsFor(id: String): Lyrics {
            lyrics?.takeIf { it.first == id }?.let { return it.second }
            val got = YouTube.lyrics(id)
            lyrics = id to got
            return got
        }

        private fun videoDone(): List<Saved> = Saves.all.value.filter { it.side == Side.Tube && it.step == Step.Done }

        private fun videoPacks(): List<Pack> = Saves.packs.value.filter { it.side == Side.Tube }

        private fun Pack.videos(): List<Saved> {
            val here = videoDone().associateBy { it.id }
            return holds.mapNotNull { here[it] }
        }

        private fun videoSingles(): List<Saved> {
            val held = videoPacks().flatMapTo(HashSet()) { it.holds }
            return videoDone().filter { it.own || it.id !in held }
        }

        private fun videoDownloads(): List<MediaItem> {
            val out = mutableListOf<MediaItem>()
            for (pack in videoPacks()) {
                val inside = pack.videos()
                if (inside.isEmpty()) continue
                val note = listOf(pack.by, count(inside.size, "video", "videos")).filter { it.isNotEmpty() }.joinToString(" • ")
                out += folder("vpack:" + pack.id, pack.title, note, inside.first().art, playlist = true)
            }
            val singles = videoSingles()
            if (singles.isNotEmpty()) out += folder("vsingles", "Single videos", count(singles.size, "video", "videos"), singles.first().art, playlist = true)
            return allActions("vdownloads", videoDone().size, videos = true) + out
        }

        private fun videoPackKids(id: String): List<MediaItem> {
            val pack = videoPacks().firstOrNull { "vpack:" + it.id == id } ?: throw Bad()
            return withActions(id, pack.videos().map { asClip(it) })
        }

        /** Songs of the words first, then videos; shorts never. Null when both asks fail. */
        private suspend fun answers(words: String): List<MediaItem>? {
            val tones = runCatching { YouTube.songs(words).map { song(it) } }
            val films = runCatching { YouTube.videos(words, YouTube.ONLY_VIDEOS).items.filter { it.kind == VideoKind.Video }.map { video(it) } }
            if (tones.isFailure && films.isFailure) return null
            return tones.getOrDefault(emptyList()) + films.getOrDefault(emptyList())
        }

        /** Songs like a song keep the queue going, as the screens do with autoplay. */
        private suspend fun like(item: MediaItem, controller: MediaSession.ControllerInfo): List<MediaItem> {
            if (!item.mediaId.startsWith("song:") || controller.packageName == own) return emptyList()
            return runCatching { YouTube.radio(item.mediaId.substringAfter(':')).map { song(it) } }.getOrDefault(emptyList())
        }

        /** One page of a list, as the ask numbered it. */
        private fun paged(all: List<MediaItem>, page: Int, pageSize: Int): List<MediaItem> =
            if (pageSize <= 0) all else all.drop(page.coerceAtLeast(0) * pageSize).take(pageSize)

        /** The playable pieces of a list, for its Play all and Shuffle rows; downloads gather every file kept. */
        private suspend fun playable(parentId: String): List<MediaItem> = when (parentId) {
            "downloads" -> musicDone().map { asSong(it) }
            "vdownloads" -> videoDone().map { asClip(it) }
            else -> (made[parentId] ?: kids(parentId)).filter { it.mediaId.startsWith("song:") || it.mediaId.startsWith("video:") }
        }

        /** Play all and Shuffle at the head of every list that holds playable items. */
        private fun withActions(parent: String, all: List<MediaItem>): List<MediaItem> {
            val playable = all.filter { it.mediaId.startsWith("song:") || it.mediaId.startsWith("video:") }
            if (playable.isEmpty()) return all
            return allActions(parent, playable.size, playable.first().mediaId.startsWith("video:")) + all
        }

        private fun allActions(parent: String, n: Int, videos: Boolean): List<MediaItem> {
            if (n == 0) return emptyList()
            val note = count(n, if (videos) "video" else "song", if (videos) "videos" else "songs")
            return listOf(action("all:$parent", "Play all", note), action("shuffle:$parent", "Shuffle", note))
        }

        private fun action(id: String, title: String, note: String): MediaItem {
            val words = MediaMetadata.Builder().setTitle(title).setSubtitle(note).setMediaType(MediaMetadata.MEDIA_TYPE_PLAYLIST).setIsBrowsable(false).setIsPlayable(true)
            return MediaItem.Builder().setMediaId(id).setMediaMetadata(words.build()).build().also { remember(it) }
        }

        private fun folder(id: String, title: String, note: String? = null, art: String? = null, playlist: Boolean = false): MediaItem {
            val words = MediaMetadata.Builder().setTitle(title).setMediaType(if (playlist) MediaMetadata.MEDIA_TYPE_PLAYLIST else MediaMetadata.MEDIA_TYPE_FOLDER_MIXED).setIsBrowsable(true).setIsPlayable(false)
            if (!note.isNullOrEmpty()) words.setSubtitle(note)
            if (!art.isNullOrEmpty()) words.setArtworkUri(Uri.parse(art))
            return MediaItem.Builder().setMediaId(id).setMediaMetadata(words.build()).build().also { remember(it) }
        }

        private fun song(t: Track): MediaItem {
            val words = MediaMetadata.Builder().setTitle(t.title).setArtist(t.artist).setAlbumTitle(t.album).setMediaType(MediaMetadata.MEDIA_TYPE_MUSIC).setIsBrowsable(false).setIsPlayable(true)
            if (t.durationMs > 0) words.setDurationMs(t.durationMs)
            t.coverAt(720).takeIf { it.isNotEmpty() }?.let { words.setArtworkUri(Uri.parse(it)) }
            return MediaItem.Builder().setMediaId("song:" + t.id).setMediaMetadata(words.build()).build().also { remember(it) }
        }

        private fun video(v: Video): MediaItem {
            val words = MediaMetadata.Builder().setTitle(v.title).setArtist(v.by).setMediaType(MediaMetadata.MEDIA_TYPE_VIDEO).setIsBrowsable(false).setIsPlayable(true)
            if (v.lastsMs > 0) words.setDurationMs(v.lastsMs)
            words.setArtworkUri(Uri.parse(v.still))
            return MediaItem.Builder().setMediaId("video:" + v.id).setMediaMetadata(words.build()).build().also { remember(it) }
        }

        /** Downloads keep their art online for the car; a private file path is of no use to another app. */
        private fun Saved.coverForCar(): String = art.ifEmpty { cover }

        private fun asSong(s: Saved): MediaItem = song(s.track.copy(cover = s.coverForCar()))

        private fun asClip(s: Saved): MediaItem = video(s.video.copy(art = s.coverForCar()))

        private fun count(n: Int, one: String, many: String): String = when (n) { 0 -> ""; 1 -> "1 $one"; else -> "$n $many" }

        private fun clock(ms: Long): String {
            val s = (ms / 1000).coerceAtLeast(0)
            return if (s >= 3600) "%d:%02d:%02d".format(s / 3600, s / 60 % 60, s % 60) else "%d:%02d".format(s / 60, s % 60)
        }

        private fun <T> ConcurrentHashMap<String, T>.hold(key: String, value: T, most: Int) {
            if (size >= most) clear()
            put(key, value)
        }

        /** Keeps what was shown for asks that carry only ids, and forgets it all once it grows long. */
        private fun remember(item: MediaItem) {
            if (seen.size >= 600) seen.clear()
            seen[item.mediaId] = item
        }

        /** An id the car already knows, or one from before this talk: what the phone kept says what it was. */
        private fun known(mediaId: String): MediaItem? {
            seen[mediaId]?.let { return it }
            return when {
                mediaId == "root" -> folder("root", "BloodyTube")
                mediaId == "home" -> folder("home", "Home", "Picks made for your taste")
                mediaId == "liked" -> folder("liked", "Liked songs")
                mediaId == "library" -> folder("library", "Library", "Playlists, albums and artists")
                mediaId == "downloads" -> folder("downloads", "Downloads")
                mediaId == "lyrics" -> folder("lyrics", "Lyrics", "Lines of the song playing now")
                mediaId == "videos" -> folder("videos", "Videos", "Subscriptions and liked videos")
                mediaId == "moods" -> folder("moods", "Moods")
                mediaId == "listen" -> folder("listen", "Listen again")
                mediaId == "singles" -> folder("singles", "Single songs")
                mediaId == "subs" -> folder("subs", "Subscriptions")
                mediaId == "vidliked" -> folder("vidliked", "Liked videos")
                mediaId == "vidheard" -> folder("vidheard", "History")
                mediaId == "vdownloads" -> folder("vdownloads", "Downloads")
                mediaId == "vsingles" -> folder("vsingles", "Single videos")
                mediaId.startsWith("channel:") -> Keep.follows.value.firstOrNull { "channel:" + it.id == mediaId }?.let { folder(mediaId, it.title, "Channel", it.face.ifEmpty { it.still }) }
                mediaId.startsWith("pack:") -> musicPacks().firstOrNull { "pack:" + it.id == mediaId }?.let { p -> folder(mediaId, p.title, p.by, p.songs().firstOrNull()?.coverForCar(), playlist = true) }
                mediaId.startsWith("vpack:") -> videoPacks().firstOrNull { "vpack:" + it.id == mediaId }?.let { p -> folder(mediaId, p.title, p.by, p.videos().firstOrNull()?.art, playlist = true) }
                else -> forId(mediaId)
            }
        }

        /** An id that names a song or a video: the stores on the phone say what it was. */
        private fun forId(mediaId: String): MediaItem? {
            val id = mediaId.substringAfter(':')
            if (mediaId.startsWith("song:")) return Saves.find(Side.Music, id)?.takeIf { it.step == Step.Done }?.let { asSong(it) }
                ?: (Keep.likedSongs.value + Keep.heard.value).firstOrNull { it.id == id }?.let { song(it) }
            if (mediaId.startsWith("video:")) return Saves.find(Side.Tube, id)?.takeIf { it.step == Step.Done }?.let { asClip(it) }
                ?: (Keep.likedVideos.value + Keep.watched.value).firstOrNull { it.id == id }?.let { video(it) }
            return null
        }
    }

    private class Sources : MediaSource.Factory {
        private val inner = ProgressiveMediaSource.Factory(Pipe.Factory())
        private val files = ProgressiveMediaSource.Factory(FileDataSource.Factory())
        override fun getSupportedTypes(): IntArray = inner.supportedTypes
        override fun setDrmSessionManagerProvider(provider: DrmSessionManagerProvider): MediaSource.Factory = this
        override fun setLoadErrorHandlingPolicy(policy: LoadErrorHandlingPolicy): MediaSource.Factory { inner.setLoadErrorHandlingPolicy(policy); return this }
        override fun createMediaSource(item: MediaItem): MediaSource {
            val id = item.mediaId.substringAfter(':')
            fun of(kind: String) = inner.createMediaSource(item.buildUpon().setUri(Uri.parse("bt://$kind/$id")).build())
            val side = if (item.mediaId.startsWith("video:")) Side.Tube else Side.Music
            // Downloads play from the phone, also without a connection.
            val played = Saves.ready(side, id)?.let { s ->
                fun kept(part: String) = files.createMediaSource(item.buildUpon().setUri(Uri.fromFile(Saves.file(s, part))).build())
                if (side == Side.Tube) MergingMediaSource(kept("picture"), kept("heard")) else kept("sound")
            } ?: if (side == Side.Music) of("sound") else EitherSource(item, id) { film ->
                if (film?.ended == true) HlsMediaSource.Factory(Pieces.Factory(id, film)).createMediaSource(item.buildUpon().setUri(Pieces.start(id)).setMimeType(MimeTypes.APPLICATION_M3U8).build())
                else if (film == null || film.live.isEmpty()) MergingMediaSource(of("picture"), of("heard"))
                else HlsMediaSource.Factory(DefaultHttpDataSource.Factory().setUserAgent(film.picture.userAgent)).createMediaSource(item.buildUpon().setUri(film.live).setMimeType(MimeTypes.APPLICATION_M3U8).build())
            }
            // A lyric line asks for the song to start at its own time.
            val clip = item.clippingConfiguration
            return if (clip == MediaItem.ClippingConfiguration.UNSET) played else ClippingMediaSource.Builder(played).setClippingConfiguration(clip).build()
        }
    }
}
