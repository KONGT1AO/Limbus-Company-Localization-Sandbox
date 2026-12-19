package com.example.limbuszhcn

import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.core.updateTransition
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.RowScope
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonColors
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput

@Composable
private fun Modifier.pressMotion(source: MutableInteractionSource): Modifier {
    val pressed by source.collectIsPressedAsState()
    val scale by animateFloatAsState(
        if (pressed) .97f else 1f,
        animationSpec = spring(dampingRatio = .78f, stiffness = 750f),
        label = "Press"
    )
    return graphicsLayer {
        scaleX = scale
        scaleY = scale
    }
}

@Composable
internal fun MotionButton(
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    shape: Shape = ButtonDefaults.shape,
    colors: ButtonColors = ButtonDefaults.buttonColors(),
    content: @Composable RowScope.() -> Unit
) {
    val source = remember { MutableInteractionSource() }
    Button(
        onClick = onClick, modifier = modifier.pressMotion(source), enabled = enabled,
        shape = shape, colors = colors, interactionSource = source, content = content
    )
}

@Composable
internal fun MotionOutlinedButton(
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    shape: Shape = ButtonDefaults.outlinedShape,
    content: @Composable RowScope.() -> Unit
) {
    val source = remember { MutableInteractionSource() }
    OutlinedButton(
        onClick = onClick, modifier = modifier.pressMotion(source), enabled = enabled,
        shape = shape, interactionSource = source, content = content
    )
}

@Composable
internal fun MotionTextButton(onClick: () -> Unit, content: @Composable RowScope.() -> Unit) {
    val source = remember { MutableInteractionSource() }
    TextButton(
        onClick = onClick, modifier = Modifier.pressMotion(source),
        interactionSource = source, content = content
    )
}

// Dialogs have their own window. Animate its contents and retain the model just for the exit.
@Composable
internal fun <T : Any> MotionDialog(
    model: T?,
    holdMillis: Int = 0,
    content: @Composable (T, Modifier) -> Unit
) {
    val transition = updateTransition(model, label = "Dialog")
    val amount by transition.animateFloat(
        transitionSpec = { if (targetState == null) tween(125, holdMillis) else tween(175) },
        label = "Dialog visibility"
    ) { if (it == null) 0f else 1f }
    val item = model ?: transition.currentState ?: return
    val modifier = Modifier.graphicsLayer {
        alpha = amount
        scaleX = .96f + .04f * amount
        scaleY = scaleX
    }
    content(item, if (model == null) modifier.blockInput() else modifier)
}

internal fun Modifier.blockInput(): Modifier = pointerInput(Unit) {
    awaitPointerEventScope {
        while (true) {
            awaitPointerEvent(PointerEventPass.Initial).changes.forEach { it.consume() }
        }
    }
}
