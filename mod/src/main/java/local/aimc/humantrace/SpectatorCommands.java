package local.aimc.humantrace;

import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;
import net.minecraft.client.Minecraft;
import net.minecraft.commands.Commands;
import net.minecraft.core.BlockPos;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.network.chat.Component;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.HitResult;
import net.neoforged.api.distmarker.Dist;
import net.neoforged.bus.api.SubscribeEvent;
import net.neoforged.fml.common.EventBusSubscriber;
import net.neoforged.neoforge.client.event.RegisterClientCommandsEvent;

import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse;
import java.time.Duration;

@EventBusSubscriber(modid = HumanTraceMod.MOD_ID, value = Dist.CLIENT)
public final class SpectatorCommands {
    private static final Minecraft MC = Minecraft.getInstance();
    private static final HttpClient HTTP = HttpClient.newBuilder().connectTimeout(Duration.ofSeconds(3)).build();
    private static final URI OPERATOR = URI.create("http://127.0.0.1:4173/api/debug/operator");
    private static boolean sending;

    @SubscribeEvent
    public static void register(RegisterClientCommandsEvent event) {
        var root = Commands.literal("alch");
        for (String operation : new String[]{"dig", "vein", "walk", "tunnel"}) {
            var action = Commands.literal(operation);
            for (String selection : new String[]{"look", "here", "below"}) {
                action.then(Commands.literal(selection).executes(ctx -> order(operation, selection)));
            }
            root.then(action);
        }
        root.then(Commands.literal("release").executes(ctx -> order("release", "")));
        event.getDispatcher().register(root);
    }

    private static int order(String operation, String selection) {
        var player = MC.player;
        if (player == null || MC.level == null) return 0;
        if (sending) return say("上一条指令还在提交中");
        if (!player.isSpectator()) return say("请先进入旁观模式");
        JsonObject body = new JsonObject();
        if (operation.equals("release")) {
            body.addProperty("mode", "release");
        } else {
            BlockPos target = player.blockPosition();
            if (selection.equals("below")) target = target.below();
            if (selection.equals("look")) {
                var ray = player.pick(128, 1.0F, false);
                if (!(ray instanceof BlockHitResult hit) || hit.getType() != HitResult.Type.BLOCK)
                    return say("准星 128 格内没有指中方块");
                target = operation.equals("walk") ? hit.getBlockPos().relative(hit.getDirection()) : hit.getBlockPos();
            }
            if (!MC.level.hasChunkAt(target)) return say("目标区块尚未加载");
            var state = MC.level.getBlockState(target);
            String block = BuiltInRegistries.BLOCK.getKey(state.getBlock()).getPath();
            if (operation.equals("dig") && state.isAir()) return say("目标是空气。玩家脚下的方块请用 below");
            if (operation.equals("vein") && !block.endsWith("_ore")) return say("请选择矿脉中的一块矿石");
            JsonArray pos = new JsonArray();
            pos.add(target.getX()); pos.add(target.getY()); pos.add(target.getZ());
            body.addProperty("mode", "spectator");
            body.addProperty("operation", operation);
            body.addProperty("dimension", MC.level.dimension().identifier().toString().replaceFirst("^minecraft:", ""));
            body.addProperty("block", block);
            body.add("target", pos);
            say("提交 " + operation + " " + pos + " (" + block + ")");
        }
        sending = true;
        var request = HttpRequest.newBuilder(OPERATOR).timeout(Duration.ofSeconds(155))
                .header("Content-Type", "application/json")
                .POST(HttpRequest.BodyPublishers.ofString(body.toString())).build();
        HTTP.sendAsync(request, HttpResponse.BodyHandlers.ofString()).whenComplete((response, error) ->
            MC.execute(() -> {
                sending = false;
                if (error != null) { say("未收到本地调试台回执：" + error.getMessage()); return; }
                try {
                    var json = JsonParser.parseString(response.body()).getAsJsonObject();
                    String key = response.statusCode() == 200 ? "reply" : "error";
                    say(json.get(key).getAsString());
                } catch (RuntimeException invalid) { say("本地调试台返回了无法识别的回执，HTTP " + response.statusCode()); }
            }));
        return 1;
    }

    private static int say(String text) {
        if (MC.player != null) MC.gui.getChat().addMessage(Component.literal("[Alch] " + text));
        return 0;
    }
}
