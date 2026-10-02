interface User {
  name: string;
  languages: string[];
}

export function greet(user: User): string {
  const langs = user.languages.join(", ");
  return `Hello, ${user.name}! You write ${langs}.`;
}

console.log(greet({ name: "world", languages: ["C++", "TypeScript"] }));
