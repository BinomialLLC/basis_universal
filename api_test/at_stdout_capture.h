// File: at_stdout_capture.h - basisu_api_test: stdout_capture, which captures what the library prints to stdout (shared by the groups
// that check printed messages and warnings).
#pragma once

#include <string>
#include <stdio.h>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#define AT_DUP _dup
#define AT_DUP2 _dup2
#define AT_CLOSE _close
#define AT_READ _read
#define AT_FILENO _fileno
#else
#include <unistd.h>
#define AT_DUP dup
#define AT_DUP2 dup2
#define AT_CLOSE close
#define AT_READ read
#define AT_FILENO fileno
#endif

namespace at
{
	// Captures what's printed to stdout (the library's messages and warnings) between construction and finish(), through a pipe (no files).
	// stdout_capture(stderr) captures the library's errors instead.
	// The captured output must stay below the pipe's buffer (64 KB requested; at least 4 KB): these encodes print a line or two.
	class stdout_capture
	{
		int m_saved = -1, m_read = -1;
		FILE* m_pStream;
	public:
		stdout_capture(const stdout_capture&) = delete;
		stdout_capture& operator=(const stdout_capture&) = delete;
		explicit stdout_capture(FILE* pStream = stdout) : m_pStream(pStream)
		{
			int fds[2];
			fflush(m_pStream);
#ifdef _WIN32
			if (_pipe(fds, 65536, _O_BINARY) != 0)
				return;
#else
			if (pipe(fds) != 0)
				return;
#endif
			m_saved = AT_DUP(AT_FILENO(m_pStream));
			if (m_saved < 0)
			{
				AT_CLOSE(fds[0]);
				AT_CLOSE(fds[1]);
				return;
			}
			if (AT_DUP2(fds[1], AT_FILENO(m_pStream)) < 0)
			{
				AT_CLOSE(m_saved);
				m_saved = -1;
				AT_CLOSE(fds[0]);
				AT_CLOSE(fds[1]);
				return;
			}
			AT_CLOSE(fds[1]);
			m_read = fds[0];
		}
		std::string finish()
		{
			std::string s;
			if (m_saved < 0)
				return s;
			fflush(m_pStream);
			AT_DUP2(m_saved, AT_FILENO(m_pStream));	// closes the pipe's last write end: the read below ends at EOF
			AT_CLOSE(m_saved);
			m_saved = -1;
			char buf[4096];
			for (;;)
			{
				const int n = (int)AT_READ(m_read, buf, sizeof(buf));
				if (n <= 0)
					break;
				s.append(buf, (size_t)n);
			}
			AT_CLOSE(m_read);
			m_read = -1;
			// Windows text mode stdout writes CRLF: compare with LF line ends
			std::string r;
			for (char c : s)
				if (c != '\r')
					r.push_back(c);
			return r;
		}
		~stdout_capture() { finish(); }
	};
} // namespace at
