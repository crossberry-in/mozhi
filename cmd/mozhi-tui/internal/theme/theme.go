package theme

import "github.com/charmbracelet/lipgloss"

// Color palette — glassmorphism-inspired
var (
        Primary    = lipgloss.Color("#2563EB")
        PrimaryDk  = lipgloss.Color("#1E40AF")
        PrimaryLt  = lipgloss.Color("#DBEAFE")
        Accent     = lipgloss.Color("#7C3AED")
        Success    = lipgloss.Color("#16A34A")
        SuccessLt  = lipgloss.Color("#D1FAE5")
        Warning    = lipgloss.Color("#D97706")
        WarningLt  = lipgloss.Color("#FEF3C7")
        Error      = lipgloss.Color("#DC2626")
        ErrorLt    = lipgloss.Color("#FEE2E2")
        Info       = lipgloss.Color("#0891B2")
        Text       = lipgloss.Color("#0F172A")
        TextMuted  = lipgloss.Color("#64748B")
        TextDim    = lipgloss.Color("#94A3B8")
        Bg         = lipgloss.Color("#F8FAFC")
        BgAlt      = lipgloss.Color("#F1F5F9")
        Border     = lipgloss.Color("#E2E8F0")
        BorderDk   = lipgloss.Color("#CBD5E1")
)

// Styles
var (
        TitleStyle = lipgloss.NewStyle().
                        Bold(true).
                        Foreground(Primary).
                        Padding(0, 1)

        SubtitleStyle = lipgloss.NewStyle().
                        Foreground(TextMuted).
                        Italic(true)

        SuccessStyle = lipgloss.NewStyle().
                        Foreground(Success).
                        Bold(true)

        ErrorStyle = lipgloss.NewStyle().
                        Foreground(Error).
                        Bold(true)

        WarningStyle = lipgloss.NewStyle().
                        Foreground(Warning).
                        Bold(true)

        InfoStyle = lipgloss.NewStyle().
                        Foreground(Info).

                        Bold(true)

        MutedStyle = lipgloss.NewStyle().
                        Foreground(TextMuted)

        CodeStyle = lipgloss.NewStyle().
                        Background(BgAlt).
                        Foreground(PrimaryDk).
                        Padding(0, 1)

        BadgeStyle = lipgloss.NewStyle().
                        Background(Primary).
                        Foreground(lipgloss.Color("#FFFFFF")).
                        Padding(0, 2).
                        Bold(true)

        BoxStyle = lipgloss.NewStyle().
                        Border(lipgloss.RoundedBorder()).
                        BorderForeground(BorderDk).
                        Padding(1, 2)

        SuccessBoxStyle = lipgloss.NewStyle().
                        Border(lipgloss.RoundedBorder()).
                        BorderForeground(Success).
                        Padding(1, 2)

        ErrorBoxStyle = lipgloss.NewStyle().
                        Border(lipgloss.RoundedBorder()).
                        BorderForeground(Error).
                        Padding(1, 2)

        WarningBoxStyle = lipgloss.NewStyle().
                        Border(lipgloss.RoundedBorder()).
                        BorderForeground(Warning).
                        Padding(1, 2)
)

// Banner renders the Mozhi banner
func Banner(version string) string {
        title := lipgloss.NewStyle().
                Bold(true).
                Foreground(Primary).
                Padding(0, 2)

        subtitle := lipgloss.NewStyle().
                Foreground(Accent).
                Bold(true)

        tagline := lipgloss.NewStyle().
                Foreground(TextMuted).
                Italic(true)

        return lipgloss.JoinVertical(lipgloss.Center,
                title.Render("Mozhi"),
                subtitle.Render("v"+version),
                tagline.Render("Fast • Safe • Modern"),
        )
}
