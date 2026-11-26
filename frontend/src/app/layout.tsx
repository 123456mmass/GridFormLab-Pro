import type { Metadata } from "next";
import { IBM_Plex_Sans_Thai, Inter, JetBrains_Mono, Source_Serif_4 } from "next/font/google";
import "./globals.css";
import { HybridWsProvider } from "@/lib/ws-client";
import { AppShell } from "@/components/layout/AppShell";

const ibmThai = IBM_Plex_Sans_Thai({
  subsets: ["thai", "latin"],
  weight: ["400", "500", "600", "700"],
  variable: "--font-ibm-thai",
});

const inter = Inter({
  subsets: ["latin"],
  weight: ["400", "500", "600", "700"],
  variable: "--font-inter",
});

const sourceSerif = Source_Serif_4({
  subsets: ["latin"],
  weight: ["400", "600", "700"],
  variable: "--font-source-serif",
});

const jetbrainsMono = JetBrains_Mono({
  subsets: ["latin"],
  weight: ["400", "500", "600"],
  variable: "--font-jetbrains-mono",
});

export const metadata: Metadata = {
  title: "GridFormLab Pro — Next-Gen Power-System DAE Research Platform",
  description:
    "High-performance C++17/OpenMP DAE engine + Multi-Algorithm Optimizer (NSGA-II, CMA-ES, Batch GP-EI BO), SSSA Eigenvalue Lab, Auto N-1/CCT Scanner & Live SLD Heatmap.",
};

export default function RootLayout({
  children,
}: Readonly<{
  children: React.ReactNode;
}>) {
  return (
    <html
      lang="th"
      className={`${ibmThai.variable} ${inter.variable} ${sourceSerif.variable} ${jetbrainsMono.variable} h-full`}
    >
      <body className="min-h-full bg-[#F5F8FC] text-[#1E293B]">
        <HybridWsProvider>
          <AppShell>{children}</AppShell>
        </HybridWsProvider>
      </body>
    </html>
  );
}
