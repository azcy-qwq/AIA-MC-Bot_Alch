package local.aimc.humantrace;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;
import com.mojang.blaze3d.platform.InputConstants;
import com.mojang.brigadier.arguments.StringArgumentType;
import java.util.List;
import net.minecraft.client.Minecraft;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.gui.screens.ConfirmScreen;
import net.minecraft.commands.Commands;
import net.minecraft.core.BlockPos;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.network.chat.Component;
import net.minecraft.resources.Identifier;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.HitResult;
import net.neoforged.api.distmarker.Dist;
import net.neoforged.bus.api.SubscribeEvent;
import net.neoforged.fml.common.EventBusSubscriber;
import net.neoforged.neoforge.client.event.RegisterClientCommandsEvent;
import net.neoforged.neoforge.client.event.ClientTickEvent;
import net.neoforged.neoforge.client.event.RegisterKeyMappingsEvent;
import net.neoforged.neoforge.client.settings.KeyConflictContext;
import org.lwjgl.glfw.GLFW;

import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse;
import java.time.Duration;

@EventBusSubscriber(modid = HumanTraceMod.MOD_ID, value = Dist.CLIENT)
public final class SpectatorCommands {
    private static final HttpClient HTTP = HttpClient.newBuilder().connectTimeout(Duration.ofSeconds(3)).build();
    private static final URI OPERATOR = URI.create("http://127.0.0.1:4173/api/debug/operator");
    private static boolean sending;
    private static final KeyMapping.Category CATEGORY =
            new KeyMapping.Category(Identifier.fromNamespaceAndPath("humantrace", "spectator"));
    private record Binding(String operation, KeyMapping key) {
        Binding(String operation, int code) {
            this(operation, new KeyMapping("key.humantrace." + operation, KeyConflictContext.IN_GAME,
                    InputConstants.Type.KEYSYM, code, CATEGORY));
        }
    }
    private static final List<Binding> BINDINGS = List.of(
            new Binding("dig", GLFW.GLFW_KEY_F7), new Binding("vein", GLFW.GLFW_KEY_F8),
            new Binding("walk", GLFW.GLFW_KEY_F9), new Binding("tunnel", GLFW.GLFW_KEY_F10),
            new Binding("place", GLFW.GLFW_KEY_INSERT),
            new Binding("selection", GLFW.GLFW_KEY_F12), new Binding("release", GLFW.GLFW_KEY_END));
    private static final List<String> SELECTIONS = List.of("look", "here", "below");
    private static int selected;

    @SubscribeEvent
    public static void registerKeys(RegisterKeyMappingsEvent event) {
        event.registerCategory(CATEGORY);
        for (var binding : BINDINGS) event.register(binding.key());
    }

    @SubscribeEvent
    public static void tick(ClientTickEvent.Post event) {
        Minecraft client = Minecraft.getInstance();
        if (client == null) return;
        boolean handled = false;
        for (var binding : BINDINGS) {
            while (binding.key().consumeClick()) {
                if (handled || client.screen != null || client.player == null || !client.player.isSpectator()) continue;
                handled = true;
                if (binding.operation().equals("selection")) {
                    selected = (selected + 1) % SELECTIONS.size();
                    client.gui.setOverlayMessage(Component.translatable("alch.selection." + SELECTIONS.get(selected)), false);
                } else {
                    order(binding.operation(), SELECTIONS.get(selected), true);
                }
            }
        }
    }

    @SubscribeEvent
    public static void register(RegisterClientCommandsEvent event) {
        var root = Commands.literal("alch");
        for (String operation : new String[]{"dig", "vein", "walk", "tunnel", "place"}) {
            var action = Commands.literal(operation);
            for (String selection : new String[]{"look", "here", "below"}) {
                var source = Commands.literal(selection).executes(ctx -> order(operation, selection, false));
                if (operation.equals("place")) {
                    source.then(Commands.argument("item", StringArgumentType.word()).executes(ctx ->
                            order(operation, selection, false, StringArgumentType.getString(ctx, "item"))));
                }
                action.then(source);
            }
            root.then(action);
        }
        root.then(Commands.literal("release").executes(ctx -> order("release", "", false)));
        event.getDispatcher().register(root);
    }

    private static int order(String operation, String selection, boolean confirm) {
        return order(operation, selection, confirm, null);
    }

    private static int order(String operation, String selection, boolean confirm, String item) {
        Minecraft client = Minecraft.getInstance();
        if (client == null) return 0;
        var player = client.player;
        if (player == null || client.level == null) return 0;
        if (sending) return say("上一条指令还在提交中");
        if (!player.isSpectator()) return say("请先进入旁观模式");
        var level = client.level;
        JsonObject body = new JsonObject();
        Component summary;
        if (operation.equals("release")) {
            body.addProperty("mode", "release");
            summary = Component.translatable("alch.release.detail");
        } else {
            BlockPos target = player.blockPosition();
            if (selection.equals("below")) target = target.below();
            if (selection.equals("look")) {
                var ray = player.pick(128, 1.0F, false);
                if (!(ray instanceof BlockHitResult hit) || hit.getType() != HitResult.Type.BLOCK)
                    return say("准星 128 格内没有指中方块");
                target = operation.equals("walk") || operation.equals("place")
                        ? hit.getBlockPos().relative(hit.getDirection()) : hit.getBlockPos();
            }
            if (!client.level.hasChunkAt(target)) return say("目标区块尚未加载");
            var state = client.level.getBlockState(target);
            String block = BuiltInRegistries.BLOCK.getKey(state.getBlock()).getPath();
            if (operation.equals("dig") && state.isAir()) return say("目标是空气。玩家脚下的方块请用 below");
            if (operation.equals("vein") && !block.endsWith("_ore")) return say("请选择矿脉中的一块矿石");
            JsonArray pos = new JsonArray();
            pos.add(target.getX()); pos.add(target.getY()); pos.add(target.getZ());
            body.addProperty("mode", "spectator");
            body.addProperty("operation", operation);
            body.addProperty("dimension", client.level.dimension().identifier().toString().replaceFirst("^minecraft:", ""));
            if (operation.equals("place")) {
                if (item != null) body.addProperty("item", item);
            } else body.addProperty("block", block);
            body.add("target", pos);
            summary = operation.equals("place")
                    ? Component.translatable("alch.place.target", Component.translatable("alch.selection." + selection),
                            level.dimension().identifier().toString(), target.toShortString())
                    : Component.translatable("alch.target", Component.translatable("alch.selection." + selection),
                    level.dimension().identifier().toString(), target.toShortString(), state.getBlock().getName());
        }
        if (confirm) {
            client.setScreen(new ConfirmScreen(accepted -> {
                client.setScreen(null);
                if (!accepted) return;
                if (client.player != player || client.level != level || !player.isSpectator()) {
                    say("旁观状态或世界已改变，请重新选点");
                    return;
                }
                if (!sending) send(client, body);
            }, Component.translatable("alch.confirm", Component.translatable("key.humantrace." + operation)),
                    summary, Component.translatable("alch.send"), Component.translatable("gui.cancel")));
        } else send(client, body);
        return 1;
    }

    private static void send(Minecraft client, JsonObject body) {
        sending = true;
        var request = HttpRequest.newBuilder(OPERATOR).timeout(Duration.ofSeconds(155))
                .header("Content-Type", "application/json")
                .POST(HttpRequest.BodyPublishers.ofString(body.toString())).build();
        HTTP.sendAsync(request, HttpResponse.BodyHandlers.ofString()).whenComplete((response, error) ->
            client.execute(() -> {
                sending = false;
                if (error != null) { say("未收到本地调试台回执：" + error.getMessage()); return; }
                try {
                    var json = JsonParser.parseString(response.body()).getAsJsonObject();
                    String key = response.statusCode() == 200 ? "reply" : "error";
                    say(json.get(key).getAsString());
                } catch (RuntimeException invalid) { say("本地调试台返回了无法识别的回执，HTTP " + response.statusCode()); }
            }));
    }

    private static int say(String text) {
        Minecraft client = Minecraft.getInstance();
        if (client != null && client.player != null) client.gui.setOverlayMessage(Component.literal("[Alch] " + text), false);
        return 0;
    }
}
