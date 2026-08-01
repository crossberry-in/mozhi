package spinner

import (
	"fmt"
	"time"
)

// Unicode spinner frames
var Frames = []string{"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"}

// Simple spinner that runs for a duration, calling fn each frame
func Run(duration time.Duration, message string, fn func()) {
	frames := Frames
	frameCount := len(frames)
	interval := duration / time.Duration(frameCount)
	if interval < 80*time.Millisecond {
		interval = 80 * time.Millisecond
	}

	for i := 0; i < frameCount; i++ {
		fmt.Printf("\r\033[36m%s\033[0m %s", frames[i], message)
		time.Sleep(interval)
		if fn != nil {
			fn()
		}
	}
	fmt.Printf("\r\033[32m✅\033[0m %s\n", message)
}

// Step shows a spinner step and completes
func Step(message string, fn func()) {
	Run(800*time.Millisecond, message, fn)
}

// Progress bar
func ProgressBar(progress float64, width int, label string) string {
	filled := int(float64(width) * progress / 100)
	empty := width - filled

	bar := ""
	for i := 0; i < filled; i++ {
		bar += "█"
	}
	for i := 0; i < empty; i++ {
		bar += "░"
	}

	pct := fmt.Sprintf("%3.0f%%", progress)
	return fmt.Sprintf("\r\033[36m%s\033[0m \033[37m%s\033[0m \033[32m%s\033[0m", label, bar, pct)
}

// AnimatedProgress simulates a progress bar from 0 to 100
func AnimatedProgress(label string, duration time.Duration) {
	steps := 50
	interval := duration / time.Duration(steps)
	for i := 0; i <= steps; i++ {
		progress := float64(i) / float64(steps) * 100
		fmt.Printf(ProgressBar(progress, 24, label))
		time.Sleep(interval)
	}
	fmt.Println()
}
